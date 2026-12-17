# DJR_Studio

<p align="center"><img src="docs/branding/logo-dark-bg.png" alt="DJR_Studio logo" width="220"></p>

<p align="center"><i>A native Linux DAW inspired by FL Studio</i></p>

<p align="center"><b>English</b> • <a href="README.id.md">Bahasa Indonesia</a></p>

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

A native Linux DAW built with C++20, JUCE 8, and CMake. MIDI, audio, VST3/LV2/
LADSPA plugins, a mixer, a piano roll, and a step sequencer, all in one FL
Studio-style shell of floating panels.

> **Status: beta (v1.5.0).** You can already build patterns, record, mix with
> automation and bus routing, and export to WAV — but it has not been tested
> on many distros yet. Save your important work often.
>
> **Please report bugs!** Every release is a pre-release while DJR_Studio is
> in beta. If something crashes, sounds wrong or does not do what you
> expected, [open a bug report](https://github.com/djrecycle/DJR_Studio/issues/new?template=bug_report.yml)
> — the form asks for exactly what is needed to fix it. See
> [Try the beta and help out](#try-the-beta-and-help-out).

![DJR_Studio](docs/screenshots/overview.png)

## What works

**Playlist / arrangement**

![Playlist](docs/screenshots/playlist.png)

- Eight FL-style tools: Select (marquee, move & delete groups), Paint (sweep
  clips, automatically trimmed to fill gaps), Delete, Mute, Slip, Slice (with
  a preview line), Zoom, Playback.
- Audio clips can be moved, trimmed, sliced, and warped to follow the tempo in
  two modes: resample (fast, pitch follows) or stretch (WSOLA, pitch stays the
  same).
- Each lane's height can be dragged individually.
- Patterns can be named; one pattern can be placed many times with different
  cuts without changing the pattern itself.
- The playlist always shows pattern placements — the Pattern/Song button only
  decides what plays, just like FL.
- Per-parameter automation lanes — volume, pan, and every plugin parameter —
  drawn directly below the selected track.

**Piano roll & step sequencer**

![Piano roll](docs/screenshots/piano-roll.png)

- Seven tools: Select (note marquee, move & delete groups), Draw (click to
  place a note, hold and drag to move it before letting go), Delete, Mute,
  Slice, Zoom, Playback.
- Note names drawn inside each note block, spelled like the keyboard labels,
  so a MIDI part can be read at a glance.
- Scale/key highlighting and a chord stamp with a categorized chord menu.
- **Grid ▾** in the editor strip: where notes land when drawn or moved —
  the same setting as SNAP in the header. **Ctrl+Q** pulls the selected
  notes (or all, with none selected) onto it.
- Notes are heard as they are clicked, drawn or dragged, as in FL Studio.
- FL Studio's keys: **Ctrl+A** select all, **Ctrl+D** deselect, **Ctrl+C /
  Ctrl+X / Ctrl+V** copy, cut, paste, **Ctrl+B** duplicate after itself,
  **Del** delete, **Shift+↑/↓** a semitone, **Shift+←/→** a grid step,
  **Ctrl+↑/↓** an octave, **Page Up / Page Down** zoom.
- Articulation tools: **Strum** (Alt+S or Ctrl+J), **Flam** (Alt+F or
  Ctrl+F), and **Arpeggiate** (Alt+A or Ctrl+K).
- Sticky draw length: clicking or resizing a note makes that length the
  default for the next notes you draw.
- Velocity lane and an on-screen keyboard for auditioning without MIDI
  hardware.
- A drum step sequencer that writes real notes into the same clip — one
  page = one bar, so 16 pads in 4/4 and 12 pads in 3/4. A row for every drum
  of DJR Drums (four General MIDI ones otherwise); rows can be added and
  removed, and are saved with the track.

**Mixer**

- Insert FX slots on every strip, above the fader: click a name to open the
  plugin, the dot to bypass it, right-click to move or remove; **+ FX** loads
  an effect from the plugin library.
- Three-band EQ per channel (low shelf, mid bell with adjustable frequency,
  high shelf), placed after the inserts and before the fader, with an editor
  that shows the response curve. Skipped entirely when off or flat.
- Compressor per channel and on the master (threshold, ratio, attack,
  release, make-up, soft knee, stereo-linked), after the EQ and before the
  fader. The COMP row on the strip shows the gain reduction live; off by
  default and costs nothing until switched on.
- Send/bus routing: a track can send to other buses via pre- or post-fader
  sends, or have its own output routed directly to a bus.
- Each send has its own row on the strip (drag, mouse wheel in 0.5 dB steps,
  double-click for 0 dB, right-click for bus and pre/post); **+ Send** can
  create a new bus on the spot.
- Per-track freeze: renders to a file and plays back only that render, with
  instruments & inserts taken off the CPU until unfrozen.
- Duplicate track (right-click a track): a copy at the end of the list with
  the clips or patterns, plugins and their settings, volume/pan/trim/polarity,
  EQ, routing, sends and automation. Solo and freeze are not copied.
- Automatic plugin delay compensation, so tracks with different plugin
  latencies stay in sync all the way to the master.

**Plugins & instruments**

- VST3, LV2, and LADSPA plugins (Calf, CAPS, CMT, swh-plugins, and the copies
  bundled with LMMS), with parameter state saved into the project.
- **DJR MIDI Sampler** — a built-in multi-pad sampler, loaded automatically
  onto every empty MIDI track, with a synthetic starter kit and a keyboard
  mode (one sample played across the whole piano roll).
- **DJR Audio Editor** — added automatically to every new audio track.
- Plugin editors can be detached into their own window, remembered per
  plugin.
- Per-slot bypass in the insert chain.
- **External Apps** panel: launches standalone JACK apps (e.g. Carla) as
  separate processes and connects their output to DJR_Studio's input.

**Engine**

- Realtime-safe audio engine: no allocations, file I/O, or blocking locks in
  the audio callback.
- Low-latency setup in **Preferences → Audio Device**: buffer sizes from 64
  to 1024 samples with their latency in ms, a live latency readout, and a
  **Use JACK (lowest latency)** button that sets the JACK/PipeWire period and
  restores it on quit. The device setup is remembered between sessions.
- Audio (WAV) and MIDI recording, with metronome and count-in.
- Time signatures from 4/4 to 12/8.
- 64-step undo/redo for all clip and note edits.
- Export to WAV, FLAC, or AIFF (16/24-bit, WAV also 32-bit float), with an
  optional normalize to -0.3 dBFS — offline, faster than realtime.
- Stem export (**File → Export Stems...**): one file per track through the
  full mixer, all the same length, ready to open in another DAW.

**Interface**

- Automatic interface scale for large screens (1440p/4K):
  **Preferences → Appearance → Interface scale** — Auto or 75–250%.
- Shortcut buttons in the transport header to show or hide the Playlist,
  Editor, Mixer, Plugins, and Insert Chain panels.
- The UI no longer repaints while idle, so the mouse stays responsive even
  with a maximized window.

## Try the beta and help out

DJR_Studio is in beta: it is good enough for real projects, but so far it has
only been used on a handful of computers. The quickest way to make it better
is for more people to try it and say what breaks.

1. **Try it.** Download the newest `.deb` from [Releases](https://github.com/djrecycle/DJR_Studio/releases) — every
   version is marked *Pre-release* while DJR_Studio is in beta — and install
   it as shown below, or [build it from source](#build-from-source).
2. **Use it on something real**: a beat, a recording, your own plugins. Bugs
   hide where nobody has looked yet — other distros, audio interfaces, MIDI
   controllers, VST3/LV2 plugins.
3. **Report what goes wrong.** [Open a bug report](https://github.com/djrecycle/DJR_Studio/issues/new?template=bug_report.yml) — the form asks for
   the steps, the version (Help → About DJR_Studio), your distro and audio
   device, the plugins involved, and a crash log when it crashed. One bug per
   report, please.
4. **Ideas and wishes are welcome too.** [Open an issue](https://github.com/djrecycle/DJR_Studio/issues/new) and describe
   what you were trying to do.

Even "works fine on Fedora with a Focusrite Scarlett" helps — open an issue and
say so; knowing what works matters as much as knowing what doesn't.

## Install from `.deb`

```bash
sudo apt install ./djr-studio-1.5.0-Linux.deb
```

DJR_Studio's own instruments (DJR Synth, DJR MIDI Sampler, DJR Audio Editor)
are built in and need nothing else. Third-party plugins are not included; apt
also installs **Ubuntu Studio Installer**, which adds whole sets of LV2/VST3
plugins in a few clicks. To install the suggested plugins straight away:

```bash
sudo apt install --install-suggests ./djr-studio-1.5.0-Linux.deb
```

Then press **Scan** in the Plugins panel. A project that uses a plugin this
computer does not have still opens; that plugin is left out until it is
installed, and DJR_Studio warns before a save would drop it.

Launch it from the application menu (**DJR_Studio**) or from a terminal:

```bash
djr_studio
```

Uninstall:

```bash
sudo apt remove djr-studio
```

## Build from source

Dependencies (Debian/Ubuntu):

```bash
sudo apt update
sudo apt install -y build-essential cmake git pkg-config libasound2-dev libjack-jackd2-dev libfreetype6-dev libfontconfig1-dev libx11-dev libxext-dev libxinerama-dev libxcursor-dev libxrandr-dev libgl1-mesa-dev libcurl4-openssl-dev ladspa-sdk
```

Build and run:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/djr_studio_artefacts/Release/djr_studio
```

JUCE is fetched automatically via `FetchContent`, so there is no need to clone
it separately.

> **Low on RAM?** Each JUCE compile job can use 0.5–1 GB. On machines with
> 8 GB of RAM or less, use `-j2` instead of `-j$(nproc)`.

Build a `.deb` package:

```bash
cd build && cpack -G DEB
```

The quick way, using the bundled scripts:

```bash
./scripts/run-local.sh
./scripts/reinstall-deb.sh
```

## Tests

```bash
cmake -S . -B build-debug -DDJR_STUDIO_BUILD_TESTS=ON
cmake --build build-debug -j$(nproc)
ctest --test-dir build-debug --output-on-failure
```

`djr_studio_engine_tests` runs the mixer offline without an audio device: it
loads real VST3s from the machine to prove insert effects don't silence a
track, records a WAV and reads it back, and checks undo/redo, time signatures,
the metronome, and project round-trips.

## Versioning

The version is generated automatically at configure time: the numeric part
comes from `DJR_VERSION_BASE` in `CMakeLists.txt`, the rest from
`git describe`. Every build can always be traced back to the commit it came
from — see **Help → About**.

While `DJR_VERSION_STAGE` in `CMakeLists.txt` is empty (a stable release, e.g.
`1.0.0`), the Debian package uses the version as is. If there is ever another
pre-release, `DJR_VERSION_STAGE` gets set (e.g. `beta`) and the package
becomes `1.0.0~beta` — the tilde sorts it *below* `1.0.0`, so the next stable
release is detected as an upgrade.

## Project layout

| Folder | Contents |
|---|---|
| `src/app` | JUCE bootstrap, window, session state, undo history |
| `src/audio` | engine, transport, tracks, mixer, audio clips, metronome |
| `src/midi` | MIDI input, note model, clips, piano roll model |
| `src/plugins` | plugin scanner (VST3/LV2/LADSPA), manager, chain, plugin editor window |
| `src/recording`, `src/export`, `src/project` | recording, offline render, `.djrs` files |
| `src/ui` | all GUI components |
| `tests` | offline engine tests |

## Troubleshooting

**No sound.** Open **Tools → Audio Device Settings** and make sure the right
output device is selected. On PipeWire, make sure `pipewire-audio` and
`pipewire-jack` are installed.

**Plugins not detected.** Plugins must be in one of these folders, then run
**Tools → Scan VST3 Plugins** (it scans every format). VST2 is not supported.

| Format | Folders |
|---|---|
| VST3 | `~/.vst3`, `/usr/lib/vst3`, `/usr/local/lib/vst3` |
| LV2 | `~/.lv2`, `/usr/lib/lv2`, `/usr/local/lib/lv2`, `/usr/lib/x86_64-linux-gnu/lv2` |
| LADSPA | `$LADSPA_PATH` (or `/usr/lib/ladspa`, `/usr/local/lib/ladspa`, `~/.ladspa`), `/usr/lib/x86_64-linux-gnu/ladspa`, `/usr/lib/x86_64-linux-gnu/lmms/ladspa` |

**Crackling or high latency.** In **Preferences → Audio Device**, pick a
larger buffer if you hear crackles, or a smaller one (or **Use JACK**) if
playing live feels late.

**JUCE linker errors after switching build type.** Delete the old build
folders once:

```bash
rm -rf build build-debug build-release
```

## Contributing

Bug fixes, features, translations and documentation are all welcome.

- Fork the repository, make one branch per change (`fix/...`, `feat/...`) and
  open a pull request against `master`.
- Build and run the engine tests before sending it (see
  [Build from source](#build-from-source) and [Tests](#tests)). A bug fix should
  come with a test that fails without it.
- Small, focused pull requests are the quickest to review.
- DJR_Studio is MIT-licensed, so please do not copy in code from GPL projects.
- Not sure where to start? Pick an open [issue](https://github.com/djrecycle/DJR_Studio/issues), or ask in one before
  starting on something big.

## License

See [LICENSE](LICENSE).
