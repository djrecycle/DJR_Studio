# DJR_Studio

<p align="center"><img src="docs/branding/logo-dark-bg.png" alt="DJR_Studio logo" width="220"></p>

<p align="center"><i>DAW native Linux, terinspirasi FL Studio</i></p>

<p align="center"><a href="README.md">English</a> • <b>Bahasa Indonesia</b></p>

<p align="center">
  <a href="https://github.com/djrecycle/DJR_Studio/releases">Releases</a> •
  <a href="https://github.com/djrecycle/DJR_Studio/issues">Issues</a> •
  <a href="CHANGELOG.md">Changelog</a>
</p>

<p align="center">
  <a href="https://github.com/djrecycle/DJR_Studio/actions/workflows/build-and-test.yml"><img alt="build" src="https://github.com/djrecycle/DJR_Studio/actions/workflows/build-and-test.yml/badge.svg"></a>
  <a href="https://github.com/djrecycle/DJR_Studio/releases"><img alt="release" src="https://img.shields.io/github/v/release/djrecycle/DJR_Studio?include_prereleases&label=beta"></a>
  <a href="LICENSE"><img alt="license" src="https://img.shields.io/github/license/djrecycle/DJR_Studio"></a>
  <a href="https://github.com/djrecycle/DJR_Studio/releases"><img alt="downloads" src="https://img.shields.io/github/downloads/djrecycle/DJR_Studio/total"></a>
</p>

DAW native Linux berbasis C++20, JUCE 8, dan CMake. MIDI, audio, plugin VST3/
LV2/LADSPA, mixer, piano roll, dan step sequencer dalam satu shell panel
mengambang ala FL Studio.

> **Status: beta (v1.5.0).** Sudah bisa dipakai membuat pattern, merekam, mixing
> dengan automation dan bus routing, serta meng-export WAV — tapi belum diuji
> di banyak distro. Simpan pekerjaan pentingmu sesering mungkin.
>
> **Tolong laporkan bug!** Selama masih beta, setiap rilis DJR_Studio adalah
> pre-release. Kalau aplikasi crash, bunyinya salah, atau tidak bekerja seperti
> yang diharapkan, [buat laporan bug](https://github.com/djrecycle/DJR_Studio/issues/new?template=bug_report.yml)
> — formulirnya menanyakan persis apa yang dibutuhkan untuk memperbaikinya. Lihat
> [Coba versi beta dan bantu kami](#coba-versi-beta-dan-bantu-kami).

![DJR_Studio](docs/screenshots/overview.png)

## Yang sudah jalan

**Playlist / arrangement**

![Playlist](docs/screenshots/playlist.png)

- Delapan tool ala FL: Select (marquee, geser & hapus grup), Paint (sapuan
  clip, otomatis dipotong agar pas mengisi celah), Delete, Mute, Slip, Slice
  (dengan garis pratinjau), Zoom, Playback.
- Clip audio bisa digeser, di-trim, dipotong, dan di-warp mengikuti tempo
  lewat dua mode: resample (cepat, pitch ikut berubah) atau stretch (WSOLA,
  pitch tetap).
- Tinggi tiap lane bisa ditarik sendiri-sendiri.
- Pattern bisa diberi nama; satu pattern bisa ditempatkan berkali-kali dengan
  potongan berbeda tanpa mengubah patternnya.
- Playlist selalu menampilkan penempatan pattern — tombol Pattern/Song hanya
  menentukan apa yang diputar, seperti FL.
- Automation lane per parameter — volume, pan, dan tiap parameter plugin —
  digambar langsung di bawah track yang dipilih.

**Piano roll & step sequencer**

![Piano roll](docs/screenshots/piano-roll.png)

- Tujuh tool: Select (marquee note, geser & hapus grup), Draw (sapuan note),
  Delete, Mute, Slice, Zoom, Playback.
- Nama nota ditulis di dalam tiap blok nota, dengan ejaan sama seperti label
  keyboard, sehingga bagian MIDI bisa dibaca sekilas.
- Highlight scale/key dan chord stamp dengan menu chord terkategori.
- **Quantize ▾** dengan pilihan grid (ikuti snap, 1/16, 1/8, 1 ketukan,
  1/2 bar, 1 bar); **Ctrl+Q** mengulang grid terakhir. Berlaku untuk not
  terpilih, atau semua not kalau tidak ada yang dipilih.
- Tool artikulasi: **Strum** (Ctrl+J), **Flam** (Ctrl+F), dan
  **Arpeggiate** (Ctrl+K).
- Sticky draw length: klik atau resize sebuah nota menjadikan panjangnya
  default untuk nota berikutnya yang digambar.
- Velocity lane, keyboard on-screen untuk audisi tanpa hardware MIDI.
- Step sequencer 4 lane drum yang menulis note sungguhan ke clip yang sama —
  satu halaman = satu bar, jadi 16 pad di 4/4 dan 12 pad di 3/4.

**Mixer**

- Slot insert FX di tiap strip, di atas fader: klik nama untuk membuka
  plugin, titik untuk bypass, klik kanan untuk memindah atau menghapus;
  **+ FX** memuat efek dari plugin library.
- EQ tiga band per channel (low shelf, mid bell dengan frekuensi yang bisa
  diatur, high shelf), setelah insert dan sebelum fader, dengan editor yang
  menampilkan kurva respons. Dilewati sepenuhnya saat mati atau datar.
- Send/bus routing: track bisa mengirim ke bus lain lewat send pre- atau
  post-fader, atau outputnya sendiri dialihkan langsung ke bus.
- Tiap send punya baris sendiri di strip (drag, scroll roda mouse per 0,5 dB,
  double-click untuk 0 dB, klik kanan untuk bus dan pre/post); **+ Send** bisa
  langsung membuat bus baru.
- Freeze per track: merender ke file lalu memutar hasil render itu saja,
  instrument & insert dilepas dari CPU sampai di-unfreeze.
- Plugin delay compensation otomatis, jadi track dengan latensi plugin
  berbeda tetap serentak sampai master.

**Plugin & instrumen**

- Plugin VST3, LV2, dan LADSPA (Calf, CAPS, CMT, swh-plugins, dan salinan
  bawaan LMMS), dengan state parameter ikut tersimpan ke project.
- **DJR MIDI Sampler** — sampler multi-pad bawaan, otomatis dimuat ke setiap
  track MIDI kosong, dengan starter kit sintetis dan mode keyboard (satu
  sample dimainkan di seluruh piano roll).
- **DJR Audio Editor** — otomatis ditambahkan ke setiap track audio baru.
- Editor plugin bisa dibuka sebagai jendela terpisah, diingat per plugin.
- Bypass per slot di insert chain.
- Panel **External Apps**: meluncurkan aplikasi JACK mandiri (mis. Carla)
  sebagai proses terpisah dan menyambungkan outputnya ke input DJR_Studio.

**Engine**

- Audio engine realtime-safe: tidak ada alokasi, file I/O, atau lock yang
  memblokir di audio callback.
- Setup low-latency di **Preferences → Audio Device**: buffer 64 sampai 1024
  sample beserta latensinya dalam ms, status latensi live, dan tombol
  **Use JACK (lowest latency)** yang mengatur period JACK/PipeWire dan
  mengembalikannya saat keluar. Setup device diingat antar sesi.
- Recording audio (WAV) dan MIDI, dengan metronome dan count-in.
- Time signature 4/4 sampai 12/8.
- Undo/redo 64 langkah untuk semua edit clip dan note.
- Export WAV, FLAC, atau AIFF (16/24-bit, WAV juga 32-bit float), dengan opsi
  normalisasi ke -0,3 dBFS — offline, lebih cepat dari realtime.
- Export stems (**File → Export Stems...**): satu file per track lewat mixer
  lengkap, semua sama panjang, siap dibuka di DAW lain.

**Tampilan**

- Skala tampilan otomatis untuk layar besar (1440p/4K):
  **Preferences → Appearance → Interface scale** — Auto atau 75–250%.
- Tombol pintas di header transport untuk menampilkan/menyembunyikan panel
  Playlist, Editor, Mixer, Plugins, dan Insert Chain.
- UI tidak lagi repaint saat diam, sehingga mouse tetap responsif walau
  jendela di-maximize.

## Coba versi beta dan bantu kami

DJR_Studio masih beta: sudah layak dipakai untuk project sungguhan, tapi sejauh
ini baru dipakai di beberapa komputer saja. Cara tercepat membuatnya lebih baik
adalah lebih banyak orang mencobanya dan memberi tahu apa yang rusak.

1. **Coba.** Unduh `.deb` terbaru dari [Releases](https://github.com/djrecycle/DJR_Studio/releases) — selama masih beta,
   setiap versi bertanda *Pre-release* — lalu install seperti di bawah, atau
   [build dari sumber](#build-dari-sumber).
2. **Pakai untuk sesuatu yang nyata**: bikin beat, rekaman, pakai plugin
   milikmu sendiri. Bug bersembunyi di tempat yang belum dicoba orang — distro
   lain, audio interface, MIDI controller, plugin VST3/LV2.
3. **Laporkan kalau ada yang salah.** [Buat laporan bug](https://github.com/djrecycle/DJR_Studio/issues/new?template=bug_report.yml) — formulirnya
   menanyakan langkah-langkahnya, versi (Help → About DJR_Studio), distro dan
   perangkat audio, plugin yang terlibat, dan log crash kalau aplikasinya crash.
   Satu bug per laporan, ya.
4. **Ide dan permintaan fitur juga boleh.** [Buat issue](https://github.com/djrecycle/DJR_Studio/issues/new) dan ceritakan
   apa yang ingin kamu lakukan.

Laporan seperti "lancar di Fedora dengan Focusrite Scarlett" pun membantu —
buat issue dan sampaikan; tahu apa yang berjalan sama pentingnya dengan tahu
apa yang belum.

## Install dari `.deb`

```bash
sudo apt install ./djr-studio-1.5.0-Linux.deb
```

Instrumen bawaan DJR_Studio (DJR Synth, DJR MIDI Sampler, DJR Audio Editor)
sudah tertanam di aplikasi, tidak perlu apa-apa lagi. Plugin pihak ketiga tidak
ikut di paket; apt juga memasang **Ubuntu Studio Installer**, yang bisa
menambahkan banyak plugin LV2/VST3 sekaligus dengan beberapa klik. Untuk langsung
memasang plugin yang disarankan:

```bash
sudo apt install --install-suggests ./djr-studio-1.5.0-Linux.deb
```

Lalu tekan **Scan** di panel Plugins. Project yang memakai plugin yang tidak ada
di komputer ini tetap bisa dibuka; plugin itu dilewati sampai dipasang, dan
DJR_Studio memperingatkan sebelum menyimpan akan menghapusnya.

Jalankan lewat menu aplikasi (**DJR_Studio**) atau dari terminal:

```bash
djr_studio
```

Uninstall:

```bash
sudo apt remove djr-studio
```

## Build dari sumber

Dependency (Debian/Ubuntu):

```bash
sudo apt update
sudo apt install -y build-essential cmake git pkg-config libasound2-dev libjack-jackd2-dev libfreetype6-dev libfontconfig1-dev libx11-dev libxext-dev libxinerama-dev libxcursor-dev libxrandr-dev libgl1-mesa-dev libcurl4-openssl-dev ladspa-sdk
```

Build dan jalankan:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/djr_studio_artefacts/Release/djr_studio
```

JUCE diambil otomatis lewat `FetchContent`, jadi tidak perlu di-clone terpisah.

> **RAM terbatas?** Tiap job compile JUCE bisa memakai 0,5–1 GB. Di mesin
> dengan RAM 8 GB atau kurang, pakai `-j2` alih-alih `-j$(nproc)`.

Bikin paket `.deb`:

```bash
cd build && cpack -G DEB
```

Cara cepat, memakai script yang sudah disediakan:

```bash
./scripts/run-local.sh
./scripts/reinstall-deb.sh
```

## Test

```bash
cmake -S . -B build-debug -DDJR_STUDIO_BUILD_TESTS=ON
cmake --build build-debug -j$(nproc)
ctest --test-dir build-debug --output-on-failure
```

`djr_studio_engine_tests` menjalankan mixer secara offline tanpa audio device:
memuat VST3 asli dari mesin untuk membuktikan insert effect tidak membisukan
track, merekam WAV lalu membacanya kembali, memeriksa undo/redo, time signature,
metronome, dan round-trip project.

## Versi

Versi dibentuk otomatis saat configure: bagian angka dari `DJR_VERSION_BASE` di
`CMakeLists.txt`, sisanya dari `git describe`. Binary hasil build selalu bisa
dilacak balik ke commit asalnya — lihat **Help → About**.

Selama `DJR_VERSION_STAGE` di `CMakeLists.txt` kosong (rilis stabil, mis.
`1.0.0`), paket Debian memakai versi apa adanya. Kalau nanti ada pre-release
lagi, `DJR_VERSION_STAGE` diisi (mis. `beta`) dan paketnya jadi `1.0.0~beta` -
tilde membuatnya diurutkan *di bawah* `1.0.0`, sehingga rilis stabil
berikutnya terdeteksi sebagai upgrade.

## Struktur

| Folder | Isi |
|---|---|
| `src/app` | bootstrap JUCE, window, session state, undo history |
| `src/audio` | engine, transport, track, mixer, clip audio, metronome |
| `src/midi` | MIDI input, note model, clip, piano roll model |
| `src/plugins` | scanner plugin (VST3/LV2/LADSPA), manager, chain, jendela editor plugin |
| `src/recording`, `src/export`, `src/project` | rekam, render offline, file `.djrs` |
| `src/ui` | seluruh komponen GUI |
| `tests` | test engine offline |

## Troubleshooting

**Tidak ada suara.** Buka **Tools → Audio Device Settings** dan pastikan device
output benar. Untuk PipeWire, pastikan `pipewire-audio` dan `pipewire-jack`
terpasang.

**Plugin tidak terdeteksi.** Plugin harus ada di salah satu folder berikut,
lalu jalankan **Tools → Scan VST3 Plugins** (semua format ikut di-scan). VST2
tidak didukung.

| Format | Folder |
|---|---|
| VST3 | `~/.vst3`, `/usr/lib/vst3`, `/usr/local/lib/vst3` |
| LV2 | `~/.lv2`, `/usr/lib/lv2`, `/usr/local/lib/lv2`, `/usr/lib/x86_64-linux-gnu/lv2` |
| LADSPA | `$LADSPA_PATH` (atau `/usr/lib/ladspa`, `/usr/local/lib/ladspa`, `~/.ladspa`), `/usr/lib/x86_64-linux-gnu/ladspa`, `/usr/lib/x86_64-linux-gnu/lmms/ladspa` |

**Suara kresek atau latensi tinggi.** Di **Preferences → Audio Device**, pilih
buffer lebih besar kalau terdengar kresek, atau lebih kecil (atau
**Use JACK**) kalau bermain live terasa telat.

**Linker error JUCE setelah ganti build type.** Hapus folder build lama sekali:

```bash
rm -rf build build-debug build-release
```

## Kontribusi

Perbaikan bug, fitur baru, terjemahan, dan dokumentasi semuanya diterima.

- Fork repositori ini, buat satu branch per perubahan (`fix/...`, `feat/...`),
  lalu buka pull request ke `master`.
- Build dan jalankan engine test sebelum mengirim (lihat
  [Build dari sumber](#build-dari-sumber) dan [Test](#test)). Perbaikan bug
  sebaiknya disertai test yang gagal tanpa perbaikan itu.
- Pull request yang kecil dan fokus paling cepat direview.
- DJR_Studio berlisensi MIT, jadi jangan menyalin kode dari project GPL.
- Bingung mulai dari mana? Ambil salah satu [issue](https://github.com/djrecycle/DJR_Studio/issues) yang terbuka,
  atau tanyakan dulu di issue sebelum mengerjakan sesuatu yang besar.

## Lisensi

Lihat [LICENSE](LICENSE).
