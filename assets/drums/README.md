# DJR Drums panel assets

From the DJR Drum design system (the panel's tokens, layout and kit picture).

- `drum-kit.png`: the kit drawn on the Kit page, 2000 x 1240, transparent
  background. The clickable areas in `src/ui/DrumsEditor.cpp` are percentages
  of this picture; keep the 1000:620 ratio if it is ever replaced.
- `fonts/`: Barlow, Barlow Condensed and JetBrains Mono, converted from the
  design system's WOFF2 files to TTF so JUCE can load them. Licensed under the
  SIL Open Font License 1.1, see `fonts/OFL.txt`.

All of it is compiled into the app (`djr_drums_binary_data` in CMakeLists.txt).
