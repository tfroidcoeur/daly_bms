# The portable cooler core (apps/cooler/core) as an ESP-IDF component, with the
# Kconfig values fed in as the COOLER_DEFAULT_* macros of cooler_cfg.h. A project
# picks it up with
#
#   set(EXTRA_COMPONENT_DIRS <repo>/lib/esp32 <repo>/apps/cooler/port/esp32p4/components)
set(CORE_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../../core)
set(LIB_DIR  ${CMAKE_CURRENT_LIST_DIR}/../../../../../../lib)

idf_component_register(
    SRCS
        "${CORE_DIR}/sevcon_tpdo.c"
        "${CORE_DIR}/cooler_cfg.c"
        "${CORE_DIR}/cooler.c"
        "${CORE_DIR}/canrate_probe.c"
        "${CORE_DIR}/alarm_state.c"
        "${CORE_DIR}/cooler_cmd.c"
        "${CORE_DIR}/cooler_cfg_text.c"
        "${CORE_DIR}/backlight_policy.c"
        "${ESP32KIT_LIB_DIR}/src/cmd.c"
    INCLUDE_DIRS
        "${CORE_DIR}"
        "${LIB_DIR}/can"
        "${ESP32KIT_LIB_DIR}/include"
)

target_compile_definitions(${COMPONENT_LIB} PUBLIC
    "COOLER_DEFAULT_COOL_MAX=(${CONFIG_COOLER_COOL_MAX})"
    "COOLER_DEFAULT_HOT_MIN=(${CONFIG_COOLER_HOT_MIN})"
    "COOLER_DEFAULT_TOO_HOT_MIN=(${CONFIG_COOLER_TOO_HOT_MIN})"
    "COOLER_DEFAULT_PUMP_ON=(${CONFIG_COOLER_PUMP_ON})"
    "COOLER_DEFAULT_PUMP_OFF=(${CONFIG_COOLER_PUMP_OFF})"
    "COOLER_DEFAULT_FAN_ON=(${CONFIG_COOLER_FAN_ON})"
    "COOLER_DEFAULT_FAN_OFF=(${CONFIG_COOLER_FAN_OFF})"
    "COOLER_DEFAULT_MIN_VALID=(${CONFIG_COOLER_MIN_VALID})"
    "COOLER_DEFAULT_MAX_VALID=(${CONFIG_COOLER_MAX_VALID})"
    "COOLER_DEFAULT_GAUGE_MAX=(${CONFIG_COOLER_GAUGE_MAX})"
    COOLER_DEFAULT_COB_ID=${CONFIG_COOLER_COB_ID}
    "COOLER_DEFAULT_TEMP_OFFSET=(${CONFIG_COOLER_TEMP_OFFSET})"
    "COOLER_DEFAULT_HEATSINK_OFFSET=(${CONFIG_COOLER_HEATSINK_OFFSET})"
    "COOLER_DEFAULT_CAN_BITRATE=(${CONFIG_COOLER_CAN_BITRATE})"
    "COOLER_DEFAULT_STALE_MS=(${CONFIG_COOLER_STALE_MS})"
    "COOLER_DEFAULT_BOOT_GRACE_MS=(${CONFIG_COOLER_BOOT_GRACE_MS})"
    "COOLER_DEFAULT_OVERRIDE_MS=(${CONFIG_COOLER_OVERRIDE_MS})"
    "COOLER_DEFAULT_ACK_MS=(${CONFIG_COOLER_ACK_MS})"
    "COOLER_DEFAULT_CLEAR_HOLDOFF_MS=(${CONFIG_COOLER_CLEAR_HOLDOFF_MS})"
)
