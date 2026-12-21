# One firmware per card. platformio.ini picks the card with -DVGM_CARD=... (cmake_extra_args):
#   (none)     the standalone player: plays the SD card's VGM files on its own
#   <card>     a card driven by another computer: its sources, pins and the files built into it
#              are in src/<card>/card.cmake (spectrum: the ZX Spectrum card, hardware/)
set(player_srcs "led.c" "vgmfile.c" "vgmplay.cpp" "engine.cpp" "sap.cpp")
if(VGM_CARD)
    include(${CMAKE_CURRENT_LIST_DIR}/${VGM_CARD}/card.cmake)
    set(srcs ${card_srcs})
else()
    set(srcs "main.c" "tone.c" ${player_srcs})
    set(card_embed "")
endif()
idf_component_register(SRCS ${srcs} INCLUDE_DIRS "." REQUIRES ymfm EMBED_FILES ${card_embed})
if(card_pins)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE "CARD_PINS=\"${card_pins}\"")
endif()
