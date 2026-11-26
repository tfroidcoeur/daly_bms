# Shared ESP-IDF code for both firmwares: a TWAI implementation of
# lib/can/can_link.h. A project picks it up with
#
#   set(EXTRA_COMPONENT_DIRS <repo>/lib/esp32)
#
# and `REQUIRES lier_esp` in its main component. NVS helpers are in the
# lier shared lib (idf/lier_nvs).
idf_component_register(
    SRCS
        "twai_link.c"
    INCLUDE_DIRS
        "."
        "../../can"
    REQUIRES
        driver lier_nvs
    PRIV_REQUIRES
        log
)
