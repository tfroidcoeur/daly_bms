# apps/cooler (this file is apps/cooler/port/esp32p4/main/CMakeLists.txt)
set(APP_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../..)
set(UI_DIR ${APP_ROOT}/ui)

idf_component_register(
    SRCS
        "main.c"
        "board.c"
        "can_source.c"
        "lvgl_glue.c"
        "fake_source.c"
        "${UI_DIR}/ui_cooler.c"
        "${UI_DIR}/gauge.c"
        "${UI_DIR}/status_row.c"
        "${UI_DIR}/page_detail.c"
        "${UI_DIR}/alarm_ui.c"
        "${UI_DIR}/fonts/font_cooler_digits_180.c"
    INCLUDE_DIRS
        "."
        "${UI_DIR}"
    REQUIRES
        cooler_core cooler_console lier_esp esp32kit_nvs
        esp_lcd esp_driver_i2c esp_driver_ledc esp_driver_gpio esp_hw_support
        esp_timer esp_system freertos log heap
)

# lv_font_conv emits `#include "lvgl/lvgl.h"` unless this is defined; under
# ESP-IDF the header is on the include path as plain "lvgl.h".
target_compile_definitions(${COMPONENT_LIB} PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
