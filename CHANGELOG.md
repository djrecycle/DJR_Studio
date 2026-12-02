# Changelog

Semua perubahan penting ke DJR_Studio dicatat di sini. Format mengikuti
gaya [Keep a Changelog](https://keepachangelog.com/), versi mengikuti
[Semantic Versioning](https://semver.org/).

## [Belum dirilis]

### Ditambahkan
- **Session** — aplikasi dibuka dengan jendela pemilih session: **Recent**,
  **Open**, atau **New**. Tiap session punya folder sendiri (`Samples`,
  `Recordings`, `Renders`) dan menyimpan pekerjaan, setelan, tema, serta tata
  letak panel. *File → New Session / Open Session* memakai jendela yang sama.
  Project lama tetap bisa dibuka. `djr_studio lagu.djrs` langsung membukanya.

### Diubah
- Playlist terbuka lebih besar (144 px per bar dan 72 px per track, sebelumnya
  56 dan 36) sehingga nada di dalam klip terlihat bentuknya, bukan hanya garis.

### Diperbaiki
- Dialog milik plugin (mis. Load/Save preset di synthv1) tidak lagi tertinggal di
  belakang jendela lain dan membuat aplikasi tampak macet.
- Nama preset kini bisa diketik di plugin Qt seperti synthv1: tombol keyboard di bilah
  jendela plugin memberikan keyboard ke plugin (bawaan mati, diingat per plugin).
- Pindah project kini menanyakan simpan dulu, dan langkah undo milik project
  sebelumnya tidak lagi terbawa ke project berikutnya.
- Project yang dibuka segera setelah aplikasi mulai tidak lagi bisa tertimpa
  isi sesi kosong.
- Status bypass insert ikut tersimpan di project.

## [v1.5.0] - 2026-11-29

### Ditambahkan
- **Insert FX di mixer strip** — tiap strip menampilkan daftar insert-nya
  sendiri di atas fader: klik nama untuk membuka plugin, titik untuk bypass,
  klik kanan untuk memindah atau menghapus. **+ FX** memuat efek dari plugin
  library. Chain yang lebih dari empat dilipat menjadi "... N more".
- **EQ tiga band per channel** — low shelf, mid bell dengan frekuensi yang
  bisa diatur, dan high shelf, dijalankan setelah insert dan sebelum fader.
  Editor-nya menampilkan kurva respons, knob, tombol on/off, dan Reset.
  Pengaturan disimpan di project; saat EQ mati atau datar, proses dilewati.
- **Kontrol send di mixer strip** — tiap send punya baris sendiri berisi nama
  bus dan level (drag, scroll per 0,5 dB, double-click untuk 0 dB, klik kanan
  untuk bus/pre-post/hapus). **+ Send** bisa langsung membuat bus baru.
- **Setup low-latency** — *Preferences → Audio Device* punya pilihan buffer
  64–1024 beserta latensinya dalam ms, status latensi live, dan tombol
  **Use JACK (lowest latency)** yang mengatur period JACK/PipeWire lalu
  mengembalikannya saat aplikasi ditutup. Setup device kini diingat antar
  sesi (sebelumnya selalu kembali ke ALSA/512). Status bar menampilkan
  ukuran buffer yang sedang dipakai.
- **Nama nota di piano roll** — nama nota ditulis di dalam blok nota, dengan
  ejaan sama seperti label keyboard.
- **Tombol pintas panel** di header transport untuk Playlist, Editor, Mixer,
  Plugins, dan Insert Chain, yang ikut menyala sesuai status panel.

### Diperbaiki
- Mouse terasa telat mengikuti pointer saat jendela di-maximize — UI tidak
  lagi repaint penuh saat diam (CPU UI thread idle turun dari ~21% ke ~3%).
- Angka "MASTER x dB" di header mixer kini bergerak live (sebelumnya -inf).
- Jendela editor plugin terpisah kini bisa ditutup lewat tombol X.
- Daftar device audio di Preferences tidak lagi menimpa blok latensi.
- Sudut popup menu tidak lagi menampilkan piksel sisa, dan sudut tooltip
  tidak lagi hitam.
- Panel mixer bisa di-scroll vertikal saat tingginya kurang, sehingga
  baris-baris strip tidak saling menumpuk.

### Lainnya
- README kini berbahasa Inggris sebagai default; versi Indonesia dipindah ke
  `README.id.md`.

## [v1.4.0] - 2026-11-26

### Ditambahkan
- **Export Stems** — *File → Export Stems...* menulis satu file audio per
  track ke folder pilihan, dinamai sesuai posisi mixer ("03 Lead Synth.wav").
  Tiap stem dirender lewat mixer lengkap (fader, pan, insert, dan efek bus
  ikut), termasuk lewat send ke bus bersama, sehingga semua stem dijumlah
  kembali sama dengan mixdown. Semua stem sama panjang agar sejajar di DAW
  lain. Track yang di-mute, masuk ke bus yang di-mute, atau benar-benar sunyi
  dilewati dan dilaporkan.

### Diperbaiki
- Angka **MASTER dB** di transport bar hampir tidak bergerak saat fader atau
  velocity diturunkan — nilai meter dikonversi ke dB dua kali. Sekarang
  turun 6 dB kalau fader diturunkan setengah, sesuai yang terdengar.
- Render yang sama dua kali kini menghasilkan file yang identik: fader yang
  digeser saat tidak ada audio diproses tidak lagi "ramp" dari posisi lama di
  awal export.
- Efek delay/reverb tidak lagi membawa ekor render sebelumnya ke awal render
  berikutnya (plugin di-reset tiap render).
- Aplikasi tidak lagi crash (SEGV di splash screen) saat dibuka dari terminal
  yang tidak bisa terhubung ke X display, misalnya setelah KWin restart;
  sekarang keluar dengan pesan yang menjelaskan penyebab dan solusinya.

## [v1.3.0] - 2026-11-23

### Ditambahkan
- **Skala tampilan otomatis untuk layar besar** — di monitor 1440p/4K
  aplikasi tidak lagi tampil kecil. Mode **Auto** memilih skala dari resolusi
  dan DPI layar (mis. 150% di 4K 27"), tanpa menggandakan skala yang sudah
  diterapkan desktop. Preferences → Appearance → *Interface scale*:
  Auto, 75–250%, berlaku langsung dan diingat. Semua jendela ikut — menu,
  tooltip, dialog, panel terpisah.
- **Logo DJR di menu bar** — versi sederhana logo (panah recycle + not musik)
  menggantikan kotak gradien, digambar sebagai vektor sehingga tajam di semua
  skala.

### Diperbaiki
- **Ikon toolbar** Playlist dan Editor terlalu rapat sampai menggumpal —
  sekarang lebih besar dengan garis yang menyesuaikan ukuran ikon.
- Tombol **Quantize** tertimpa badge Key | Chord di layar sempit; sekarang
  jumlah not disembunyikan dulu, lalu tombol diringkas menjadi "Q".
- **Layout panel** tidak mengisi jendela (strip kosong di kanan) setelah
  sebuah project dibuka. Layout yang tersimpan di project juga tidak pernah
  dipulihkan — sekarang dipulihkan dan diskalakan ke ukuran jendela, juga
  saat jendela diubah ukurannya.

### Lainnya
- `scripts/reinstall-deb.sh` yang dijalankan tanpa terminal berhenti rapi
  setelah paket jadi dan menampilkan perintah install, alih-alih gagal di `sudo`.

## [v1.2.0] - 2026-10-20

### Ditambahkan
- **Quantize di piano roll** — tombol **Quantize ▾** dengan pilihan grid
  (ikuti snap, 1/16, 1/8, 1 ketukan, 1/2 bar, 1 bar); **Ctrl+Q** mengulang
  grid terakhir. Hanya not terpilih, atau semua not kalau tidak ada yang dipilih.
- **Export lebih lengkap** — WAV, FLAC, atau AIFF; 16-bit, 24-bit, atau
  32-bit float (WAV); opsi normalisasi ke puncak -0.3 dBFS. Pilihan terakhir diingat.
- **DJR MIDI Sampler** — instrumen sampler bawaan multi-pad, otomatis dimuat
  ke setiap track MIDI kosong, dengan starter kit sintetis dan mode keyboard
  (satu sample dimainkan di seluruh piano roll).
- **Track Bass dan Pad bawaan** punya suara preview-synth sendiri.
- **Panel External Apps** — meluncurkan aplikasi JACK mandiri (misalnya Carla)
  sebagai proses terpisah dan menyambungkan outputnya ke input DJR_Studio.
- **Dukungan plugin LADSPA** di Linux (Calf, CAPS, CMT, swh-plugins, dan
  salinan bawaan LMMS).
- **Jendela plugin terpisah** — editor plugin bisa dibuka sebagai jendela
  sendiri, diingat per plugin.
- **Bypass per slot** di insert chain.
- **DJR Audio Editor** otomatis ditambahkan ke setiap track audio baru.
- **Splash screen** dengan logo saat aplikasi dibuka, ikon aplikasi baru, dan
  watermark logo di grid playlist. Tema bawaan bergeser ke biru navy.

### Diperbaiki
- Di KDE Plasma (Wayland) dengan layar kecil, jendela utama kehilangan title
  bar dan baris menu atas tertutup panel. Sekarang jendela di-maximise lewat
  window manager.
- Aplikasi bisa hang saat memuat ulang plugin LV2 berbasis GTK.
- Editor plugin yang tidak pernah mendapat ukuran tidak lagi menghasilkan jendela kosong.
- Halaman generator yang kosong sekarang menjelaskan sebabnya.
- Scan plugin pulih dari plugin yang crash, dan menandai plugin LV2 yang
  memakai kontrol file-path yang tidak bisa dibaca.
- Plugin dengan kanal lebih sempit dari track stereo di-downmix dengan benar.
- Plugin dengan terlalu banyak kanal diberi peringatan, tidak dilewati diam-diam.
- Use-after-free di wrapper plugin, serta hapus/urutkan ulang insert per slot.
- DJR Audio Editor tidak lagi mencatat edit yang tidak mengubah apa pun.

### Lainnya
- CI memasang `ladspa-sdk`, yang dibutuhkan sejak dukungan LADSPA.

## [v1.1.0] - 2026-09-07

### Ditambahkan
- **Piano roll articulation tools** (lanjutan roadmap workflow ala FL Studio):
  - **Strum** (Ctrl+J) — nada terpilih disebar berurutan dari pitch terendah,
    seperti gitar dipetik.
  - **Flam** (Ctrl+F) — tiap nada terpilih dapat grace note pelan tepat
    sebelumnya.
  - **Arpeggiate** (Ctrl+K) — chord yang stack disusun ulang jadi berurutan
    naik, permanen di data not (beda dari arpeggiator live di ChannelSettings).
- **Sticky draw length** — klik atau resize sebuah nada di piano roll bikin
  panjang itu jadi default nada berikutnya yang digambar, alih-alih selalu
  balik ke default berdasar snap.

## [v1.0.0] - 2026-09-04

Rilis stabil pertama (sebelumnya beta).

### Ditambahkan
- Piano roll workflow tools ala FL Studio: scale/key highlighting, chord
  stamp (grouping, toggle on/off, menu terkategori).
- Tombol reset instrumen preview ke waveform + envelope default.
- CI otomatis (build + ctest) lewat GitHub Actions tiap push/PR.

### Diubah
- Status rilis dari beta ke stabil; versi tidak lagi memakai suffix `-beta`.

## [v0.2.1-beta] - 2026-08-19

### Diperbaiki
- Keymap ketik: `R` kembali jadi nada F, record dipindah ke Ctrl+R; mapping
  huruf bawaan `MidiKeyboardComponent` dimatikan supaya satu tombol tidak
  membunyikan dua nada; Ctrl/Cmd/Alt + huruf kembali murni shortcut.
- Pesan MIDI live distempel waktu sebelum masuk collector.
- Halaman Audio Device jadi default di Preferences, dengan input level
  meter supaya sumber rekaman bisa dicek sebelum tombol record ditekan.
- Meter mixer dan master dibaca dalam desibel (-60..0 dBFS), bukan
  amplitudo linier — sebelumnya sinyal normal nyaris tidak menggerakkan
  meter.

## [v0.2.0-beta] - 2026-08-12

Rilis beta pertama.

### Ditambahkan
- Playlist dan piano roll dengan tool ala FL Studio, mixer, host VST3,
  recording audio/MIDI, undo/redo, time signature 4/4 sampai 12/8,
  metronome dengan count-in, dan export WAV.

[v1.5.0]: https://github.com/djrecycle/DJR_Studio/releases/tag/v1.5.0
[v1.1.0]: https://github.com/djrecycle/DJR_Studio/releases/tag/v1.1.0
[v1.0.0]: https://github.com/djrecycle/DJR_Studio/releases/tag/v1.0.0
[v0.2.1-beta]: https://github.com/djrecycle/DJR_Studio/releases/tag/v0.2.1-beta
[v0.2.0-beta]: https://github.com/djrecycle/DJR_Studio/releases/tag/v0.2.0-beta
