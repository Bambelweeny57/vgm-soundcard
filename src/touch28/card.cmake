# The touch screen player's build (included by src/CMakeLists.txt when VGM_CARD is touch28): the
# Waveshare ESP32-S3-Touch-LCD-2.8 with its own screen, file browser and controls.
#   pio run -e touch28
# LVGL comes from boards/touch28/lvgl_dep (added by the top CMakeLists.txt for this build only).
set(card_srcs "touch28/main.c" "touch28/display.c" "touch28/ui.c" "touch28/led.c"
    "touch28/settings.c" "touch28/power.c"
    "vgmfile.c" "vgmplay.cpp" "engine.cpp" "sap.cpp")
set(card_embed "")
set(card_pins "touch28/pins.h")
set(card_requires lvgl esp_lcd nvs_flash esp_adc driver)
