# The Spectrum card's build (included by src/CMakeLists.txt when VGM_CARD is spectrum).
#   pio run -e spectrum       the card: the commands of boards/spectrum/z80/PROTOCOL.md and the loader,
#                             with the Spectrum's menu (boards/spectrum/z80/menu.bin, from menu.asm) built in
#   pio run -e spectrum_test  the stage 1 mailbox test (boards/spectrum/breadboard.md): VGM_CARD_TEST=mailbox
if(VGM_CARD_TEST STREQUAL "mailbox")
    set(card_srcs "spectrum/mailbox_test.c" "led.c")
    set(card_embed "")
else()
    set(card_srcs "spectrum/card.c" "spectrum/mailbox.c" ${player_srcs})
    set(card_embed "../boards/spectrum/z80/menu.bin")
endif()
set(card_pins "spectrum/card.h")
