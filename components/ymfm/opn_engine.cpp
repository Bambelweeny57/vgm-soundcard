// Builds ymfm_opn.cpp (unchanged from upstream) with explicit instantiations of the OPN-family
// register set and FM engine added, so that src/engine.cpp can call the engine's clock() and output()
// for single YM2612 channels, as opm_engine.cpp does for the YM2151. ymfm_opn.cpp itself is not in
// the build: this file takes its place.
#include "ymfm_opn.cpp"
template class ymfm::opn_registers_base<true>; // YM2612, YM2610
template class ymfm::fm_engine_base<ymfm::opna_registers>;
template class ymfm::opn_registers_base<false>; // YM2203
template class ymfm::fm_engine_base<ymfm::opn_registers>;
