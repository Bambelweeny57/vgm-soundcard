# ymfm (YM2151 and YM2612 parts)

From https://github.com/aaronsgiles/ymfm, commit 7c14828 (2026-12-09), by Aaron Giles, BSD
3-Clause licence (`LICENSE`). Only the files the YM2151 (OPM) and the OPN family (YM2612, and later
YM2203 / YM2610) need are copied, unchanged: `ymfm.h`, `ymfm_fm.h`, `ymfm_fm.ipp`, `ymfm_opm.*`,
`ymfm_opn.*`, `ymfm_ssg.*`, `ymfm_adpcm.*`.

Ours: `CMakeLists.txt`, `linker.lf` (runs ymfm from internal RAM), `opm_engine.cpp` and
`opn_engine.cpp` (explicit template instantiations, so that `src/engine.cpp` can make single
channels; `opn_engine.cpp` builds `ymfm_opn.cpp` itself).
