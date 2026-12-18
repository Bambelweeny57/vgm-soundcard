# PC tools

`vgmrender.cpp` renders a tune's YM2151 part on the PC with the same ymfm code and timing as the
firmware. It checks that the firmware's two-core split gives exactly the same samples as one chip,
prints each channel's peak level and writes a WAV to listen to. SegaPCM (`src/segapcm.h`) is mixed
in when the tune has it.

The Visual Studio on the user's PC has no C++ headers or Windows SDK, so it is built with Zig
(a self-contained C/C++ compiler: `pip install --target <folder> ziglang`, nothing installed
system-wide):

    zig c++ -O2 -std=c++17 -Icomponents/ymfm -o build/pc/vgmrender.exe tools/pc/vgmrender.cpp components/ymfm/ymfm_opm.cpp components/ymfm/opm_engine.cpp

It reads plain `.vgm`, so unpack a `.vgz` first (it is gzip). Then:

    build/pc/vgmrender.exe build/pc/afterburner.vgm build/pc/afterburner-ym2151.wav 60

Result 2026-12-18, After Burner, first minute: the two halves match one chip on all 3.75 million
samples; the mix peaks at 17844 and no channel comes near the 16-bit limit.
