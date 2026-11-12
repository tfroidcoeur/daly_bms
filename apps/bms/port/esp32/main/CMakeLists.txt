set(APP_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../..)
set(LIB_ROOT ${APP_ROOT}/../../lib)

set(LINK_SRCS)
set(LINK_INCS)
if(CONFIG_LIER_CM5_LINK)
    set(LINK_SRCS
        "cm5_link.c"
        "${APP_ROOT}/core/bms_link.c"
        "${LIB_ROOT}/link/link_json.c"
        "${LIB_ROOT}/link/link_line.c"
        "${LIB_ROOT}/link/link_node.c"
        "${LIB_ROOT}/link/link_tx.c"
        "${LIB_ROOT}/console/cmd.c")
    set(LINK_INCS "${LIB_ROOT}/link" "${LIB_ROOT}/console")
endif()

idf_component_register(
    SRCS
        "main.c"
        "board.c"
        "st7305.c"
        "bms_can.c"
        "run_remote.c"
        "net.c"
        "settings.c"
        "console.c"
        "${LIB_ROOT}/input/button.c"
        "${APP_ROOT}/core/daly_proto.c"
        "${APP_ROOT}/core/bms_model.c"
        "${APP_ROOT}/core/poller.c"
        "${APP_ROOT}/core/warnings.c"
        "${APP_ROOT}/core/virtual_bms.c"
        "${APP_ROOT}/core/snapshot_json.c"
        "${APP_ROOT}/core/remote.c"
        "${APP_ROOT}/core/power.c"
        ${LINK_SRCS}
        "${APP_ROOT}/ui/fonts/fixed_6x13.c"
        "${APP_ROOT}/ui/fonts/fixed_6x13b.c"
        "${APP_ROOT}/ui/fonts/fixed_7x14.c"
        "${APP_ROOT}/ui/fonts/fixed_7x14b.c"
        "${APP_ROOT}/ui/fonts/fixed_9x15.c"
        "${APP_ROOT}/ui/fonts/fixed_9x15b.c"
        "${APP_ROOT}/ui/fonts/fixed_10x20.c"
        "${APP_ROOT}/ui/fonts/fixed_10x20b.c"
        "${APP_ROOT}/ui/fonts/fixed_6x13b_2x.c"
        "${APP_ROOT}/ui/ui.c"
        "${APP_ROOT}/ui/ui_fmt.c"
        "${APP_ROOT}/ui/page_overview.c"
        "${APP_ROOT}/ui/page_pack.c"
        "${APP_ROOT}/ui/page_cells.c"
    INCLUDE_DIRS
        "."
        "${LIB_ROOT}/input"
        "${APP_ROOT}/core"
        "${APP_ROOT}/ui"
        "${APP_ROOT}/ui/fonts"
        ${LINK_INCS}
    REQUIRES
        driver esp_driver_gpio esp_driver_spi esp_driver_twai esp_lcd esp_timer
        esp_wifi esp_netif esp_event nvs_flash
        esp_http_client mbedtls console lier_esp
)

# Which way Daly's current points - see DALY_CURRENT_SIGN in core/daly_proto.h.
if(CONFIG_BMS_INVERT_CURRENT)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DALY_CURRENT_SIGN=-1)
endif()

# lv_font_conv emits `#include "lvgl/lvgl.h"` unless this is defined; under
# ESP-IDF the header is on the include path as plain "lvgl.h".
target_compile_definitions(${COMPONENT_LIB} PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
