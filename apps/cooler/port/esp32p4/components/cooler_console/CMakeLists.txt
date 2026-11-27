# NVS persistence of the cooler config and the serial console over the shared
# command table.
idf_component_register(
    SRCS
        "cooler_settings.c"
        "cooler_console.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        cooler_core freertos
    PRIV_REQUIRES
        lier_esp esp32kit_nvs console nvs_flash log
)
