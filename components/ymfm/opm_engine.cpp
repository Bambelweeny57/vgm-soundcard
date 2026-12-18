// Ours, not ymfm's: makes the YM2151 engine's functions available to src/vgmplay.cpp, which runs
// the chip's channels in two halves (one per core) with fm_engine_base::clock / output.
#include "ymfm_opm.h"
#include "ymfm_fm.ipp"

template class ymfm::fm_engine_base<ymfm::opm_registers>;
