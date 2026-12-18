idf_component_register(SRCS "ymfm_opm.cpp" "opm_engine.cpp" INCLUDE_DIRS "." LDFRAGMENTS "linker.lf")
# ymfm's debug logging prints uint32_t with %u, which is a long on this chip: harmless here.
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -Wno-unused-variable -Wno-format)
