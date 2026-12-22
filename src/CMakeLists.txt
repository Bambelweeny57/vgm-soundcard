# One firmware per card. platformio.ini picks the card with -DVGM_CARD=... (cmake_extra_args):
#   (none)     the standalone player: plays the SD card's VGM files on its own
#   <card>     a card driven by another computer: its sources, pins and the files built into it
#              are in src/<card>/card.cmake (spectrum: the ZX Spectrum card, boards/spectrum/; touch28:
#              the touch screen player on a Waveshare ESP32-S3-Touch-LCD-2.8, its own board)
set(player_srcs "led.c" "vgmfile.c" "vgmplay.cpp" "engine.cpp" "sap.cpp")
if(VGM_CARD)
    include(${CMAKE_CURRENT_LIST_DIR}/${VGM_CARD}/card.cmake)
    set(srcs ${card_srcs})
else()
    set(srcs "main.c" "tone.c" ${player_srcs})
    set(card_embed "")
endif()
idf_component_register(SRCS ${srcs} INCLUDE_DIRS "." REQUIRES ymfm ${card_requires} EMBED_FILES ${card_embed})
if(card_pins)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE "CARD_PINS=\"${card_pins}\"")
endif()
