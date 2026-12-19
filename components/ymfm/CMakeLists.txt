# opn_engine.cpp builds ymfm_opn.cpp (see there); ymfm_ssg / ymfm_adpcm are needed by the other OPN chips in it.
idf_component_register(SRCS "ymfm_opm.cpp" "opm_engine.cpp" "opn_engine.cpp" "ymfm_ssg.cpp" "ymfm_adpcm.cpp"
                       INCLUDE_DIRS "." LDFRAGMENTS "linker.lf")
# ymfm's debug logging prints uint32_t with %u, which is a long on this chip: harmless here.
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -Wno-unused-variable -Wno-format)
