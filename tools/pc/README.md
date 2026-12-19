# PC tools

`vgmrender.cpp` plays a tune on the PC through the same engine as the firmware (`src/engine.cpp`,
ymfm and our SegaPCM / SN76489). It renders the tune once with one engine part and once with two
(as the firmware splits it over its two cores), checks that both give exactly the same samples,
prints the peak levels of the FM chip, the other chips and the mix, and writes the mix as a WAV
to listen to (without the firmware's filter and automatic level).

The Visual Studio on the user's PC has no C++ headers or Windows SDK, so it is built with Zig
(a self-contained C/C++ compiler: `pip install --target <folder> ziglang`, nothing installed
system-wide):

    zig c++ -O2 -std=c++17 -Icomponents/ymfm -Isrc -o build/pc/vgmrender.exe tools/pc/vgmrender.cpp src/engine.cpp components/ymfm/ymfm_opm.cpp components/ymfm/opm_engine.cpp components/ymfm/opn_engine.cpp components/ymfm/ymfm_ssg.cpp components/ymfm/ymfm_adpcm.cpp

Add `-DPCM_SCALE=1.0f` or `-DPSG_SCALE=...` to try other levels. It reads plain `.vgm`, so unpack
a `.vgz` first (it is gzip). Then:

    build/pc/vgmrender.exe build/pc/afterburner.vgm build/pc/afterburner.wav 60

Results, first minute (or the whole tune if shorter):
- 2026-12-18, After Burner: the YM2151 halves match one chip on all 3.75 million samples; the
  YM2151 peaks at 17844.
- 2026-12-19, with the engine: After Burner the same as before (at most 1 apart, from the SegaPCM
  interpolation's rounding). Mega Drive (YM2612 + SN76489), one part against two: no sample differs.
  Peaks, FM / SN76489 (at PSG_SCALE 1.0, now 0.5) / mix: Sonic 1 Green Hill Zone 14094 / 8558 / 21770, Sonic 2 Emerald Hill Zone
  10670 / 5174 / 14332, Thunder Force IV Stage 1A 7960 / 2925 / 10591, Lemmings Stage 1
  10145 / 4096 / 13884.
- 2026-12-19, Space Harrier (YM2203 + SegaPCM), one part against two: no sample differs. Peaks,
  FM / SegaPCM + SSG: Theme 10016 / 15891, Squilla 9600 / 15337, Wiwi Jumbo 32768 / 16382 (its FM
  is that loud all through).
- 2026-12-19, Neo Geo (YM2610), one part against two: no sample differs. Metal Slug Stage 1 peaks
  at 27777 (ADPCM alone 23476), Last Resort Stage 1 at 11120.
