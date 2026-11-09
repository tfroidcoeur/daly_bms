# Shared ESP-IDF code for both firmwares: a TWAI implementation of
# lib/can/can_link.h, and small NVS helpers. A project picks it up with
#
#   set(EXTRA_COMPONENT_DIRS <repo>/lib/esp32)
#
# and `REQUIRES lier_esp` in its main component.
idf_component_register(
    SRCS
        "twai_link.c"
        "nvs_kv.c"
    INCLUDE_DIRS
        "."
        "../../can"
    REQUIRES
        driver nvs_flash
    PRIV_REQUIRES
        log
)
