#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
BUILD_TYPE="${BUILD_TYPE:-Release}"
# Not nproc: on this 4-thread laptop with 7.6 GB, -j4 and up has let systemd-oomd kill
# the whole terminal tab mid-build. 3 is the most that has been safe; JOBS=2 is
# the safer choice with other heavy applications open.
JOBS="${JOBS:-3}"
CONFIG_DIR_LOWER="$(printf '%s' "${BUILD_TYPE}" | tr '[:upper:]' '[:lower:]')"
BUILD_DIR="${REPO_ROOT}/build-${CONFIG_DIR_LOWER}"
JUCE_SOURCE_DIR=""
for candidate in \
    "${BUILD_DIR}/_deps/juce-src" \
    "${REPO_ROOT}/build/_deps/juce-src" \
    "${REPO_ROOT}/build-debug/_deps/juce-src" \
    "${REPO_ROOT}/build-release/_deps/juce-src"
do
    if [[ -d "${candidate}" ]]; then
        JUCE_SOURCE_DIR="${candidate}"
        break
    fi
done

echo "[DJR_Studio] Configure package build (${BUILD_TYPE})..."
cmake_args=(
    -S "${REPO_ROOT}"
    -B "${BUILD_DIR}"
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE}"
)

if [[ -n "${JUCE_SOURCE_DIR}" ]]; then
    echo "[DJR_Studio] Pakai cache JUCE lokal dari ${JUCE_SOURCE_DIR}"
    cmake_args+=("-DFETCHCONTENT_SOURCE_DIR_JUCE=${JUCE_SOURCE_DIR}")
fi

cmake "${cmake_args[@]}"

# CPack expands the version declared in CMakeLists.txt into this generated
# configuration. Reading it here keeps the installer aligned with future
# version bumps instead of duplicating a package name in this script.
CPACK_CONFIG="${BUILD_DIR}/CPackConfig.cmake"

if [[ ! -f "${CPACK_CONFIG}" ]]; then
    echo "[DJR_Studio] Konfigurasi CPack tidak ditemukan: ${CPACK_CONFIG}" >&2
    exit 1
fi

PACKAGE_BASENAME="$(sed -nE 's/^set\(CPACK_PACKAGE_FILE_NAME "([^"]+)"\)$/\1/p' "${CPACK_CONFIG}" | head -n 1)"

if [[ -z "${PACKAGE_BASENAME}" ]]; then
    echo "[DJR_Studio] Nama paket tidak ditemukan di: ${CPACK_CONFIG}" >&2
    exit 1
fi

PACKAGE_PATH="${BUILD_DIR}/${PACKAGE_BASENAME}.deb"

echo "[DJR_Studio] Build app..."
cmake --build "${BUILD_DIR}" -j"${JOBS}"

echo "[DJR_Studio] Build .deb package..."
(cd "${BUILD_DIR}" && cpack -G DEB)

if [[ ! -f "${PACKAGE_PATH}" ]]; then
    echo "[DJR_Studio] Package tidak ditemukan di: ${PACKAGE_PATH}" >&2
    exit 1
fi

echo "[DJR_Studio] Install ulang package..."

# sudo asks for a password on the terminal. Run without one - from an editor's
# task runner, or Claude Code's "!" prompt - it fails with "a terminal is
# required to authenticate" after the whole build has already succeeded. Only
# try when it can actually work: stdin is a terminal, or sudo needs no
# password right now (cached credentials or NOPASSWD). Otherwise stop here
# with the package built and the one command still left to run.
if [[ -t 0 ]] || sudo -n true 2>/dev/null; then
    # --reinstall: a rebuilt package keeps the version number (1.5.0 again), and
    # without it apt may take "same version" to mean "nothing to do".
    sudo apt install --reinstall -y "${PACKAGE_PATH}"
else
    echo "[DJR_Studio] Paket sudah jadi, tapi BELUM di-install: sudo butuh terminal untuk password."
    echo "[DJR_Studio] Jalankan perintah ini di terminal (mis. Konsole):"
    echo
    echo "    sudo apt install --reinstall -y \"${PACKAGE_PATH}\""
    echo
    exit 0
fi

# Say whether it really took: the binary on the system has to be the one in
# the package. Anything else - a password not given, apt skipping it - leaves
# the old app running and looks exactly like a bug in the new one.
if dpkg-deb --fsys-tarfile "${PACKAGE_PATH}" 2>/dev/null | tar -xO ./usr/bin/djr_studio 2>/dev/null | cmp -s - /usr/bin/djr_studio; then
    echo "[DJR_Studio] Selesai: /usr/bin/djr_studio sama dengan paket yang baru dibuat."
    echo "[DJR_Studio] Tutup app sampai benar-benar keluar, lalu jalankan lagi: djr_studio"
else
    echo "[DJR_Studio] GAGAL: /usr/bin/djr_studio BEDA dari paket yang baru dibuat - app yang jalan masih versi lama." >&2
    echo "[DJR_Studio] Coba di terminal: sudo apt install --reinstall -y \"${PACKAGE_PATH}\"" >&2
    exit 1
fi
