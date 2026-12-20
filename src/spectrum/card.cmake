# The Spectrum card's build (included by src/CMakeLists.txt when VGM_CARD is spectrum).
#   pio run -e spectrum       the card: the commands of spectrum/PROTOCOL.md and the loader,
#                             with the Spectrum's menu (spectrum/menu.bin, from menu.asm) built in
#   pio run -e spectrum_test  the stage 1 mailbox test (hardware/breadboard.md): VGM_CARD_TEST=mailbox
if(VGM_CARD_TEST STREQUAL "mailbox")
    set(card_srcs "spectrum/mailbox_test.c" "led.c")
    set(card_embed "")
else()
    set(card_srcs "spectrum/card.c" "spectrum/mailbox.c" ${player_srcs})
    set(card_embed "../spectrum/menu.bin")
endif()
set(card_pins "spectrum/card.h")
