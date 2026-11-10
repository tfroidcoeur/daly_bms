# ESP-IDF project for the cooler display: Waveshare ESP32-P4-WIFI6-Touch-LCD-4C
# (720x720 round MIPI-DSI panel, GT911 touch). See docs/cooler/hardware/esp32-p4-lcd-4c.md.
#
#   . ~/esp/esp-idf/export.sh
#   cd apps/cooler/port/esp32p4
#   idf.py set-target esp32p4
#   idf.py build flash monitor
#
# core/ and ui/ come from apps/cooler unchanged - the same sources the host
# simulator builds.
cmake_minimum_required(VERSION 3.16)

# lib/esp32/lier_esp: NVS helpers (and, for T9b, the TWAI link).
# components/: cooler_core (the portable core plus its Kconfig defaults) and
# cooler_console (NVS-stored config, serial console).
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../../../lib/esp32"
    "${CMAKE_CURRENT_LIST_DIR}/components"
)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lier_cooler)
