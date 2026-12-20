# One firmware per card. platformio.ini picks the card with -DVGM_CARD=... (cmake_extra_args):
#   (none)    the standalone player: plays the SD card's VGM files on its own
#   spectrum  the card driven by a ZX Spectrum (hardware/), in src/spectrum/
if(VGM_CARD STREQUAL "spectrum")
    set(srcs "spectrum/mailbox_test.c" "led.c")
else()
    set(srcs "main.c" "led.c" "tone.c" "vgmfile.c" "vgmplay.cpp" "engine.cpp")
endif()
idf_component_register(SRCS ${srcs} INCLUDE_DIRS "." REQUIRES ymfm)
