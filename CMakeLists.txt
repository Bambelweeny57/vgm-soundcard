cmake_minimum_required(VERSION 3.16.0)
# The touch screen player (VGM_CARD=touch28, src/touch28) has its own settings on top of the
# common ones, and LVGL (boards/touch28/lvgl_dep); the other firmwares get neither.
if(VGM_CARD STREQUAL "touch28")
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.touch28.defaults")
    list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/boards/touch28/lvgl_dep")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(vgm-soundcard)
