# Host build: unit tests, the headless core monitor, and the LVGL GUI simulator.
#
# The ESP32 firmware is built separately with idf.py from apps/bms/port/esp32 - it reuses
# apps/bms/core and apps/bms/ui verbatim, which is the point of keeping them platform-free.
cmake_minimum_required(VERSION 3.20)
project(lier_bms_scherm C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

add_compile_options(-Wall -Wextra)

# Which way Daly's current points - see DALY_CURRENT_SIGN in apps/bms/core/daly_proto.h.
# Settled at bring-up: under load the current must read negative.
option(BMS_INVERT_CURRENT "Daly reports discharge above the 30000 bias" OFF)
if(BMS_INVERT_CURRENT)
    set(BMS_CURRENT_SIGN -1)
    set(BMS_OTHER_SIGN    1)
else()
    set(BMS_CURRENT_SIGN  1)
    set(BMS_OTHER_SIGN   -1)
endif()

# ---------------------------------------------------------------- shared libs
# lier_common: platform-free C99 shared by every app (CAN link interface,
# button state machine, command parser).
add_library(lier_common STATIC
    lib/input/button.c
    lib/console/cmd.c
    lib/link/link_line.c
    lib/link/link_json.c
    lib/link/link_node.c
    lib/link/link_tx.c
)
target_include_directories(lier_common PUBLIC lib/can lib/input lib/console lib/link)

# lier_host: host-only support for the simulators (SocketCAN, scripted input,
# and - when SDL2 is found, see below - the SDL display).
add_library(lier_host STATIC
    lib/host/can_socketcan.c
    lib/host/sim_script.c
    lib/host/link_tty.c
)
target_include_directories(lier_host PUBLIC lib/host)
target_link_libraries(lier_host PUBLIC lier_common)
target_compile_definitions(lier_host PRIVATE _GNU_SOURCE)

# ---------------------------------------------------------------- core (portable)
set(BMS_CORE_SOURCES
    apps/bms/core/daly_proto.c
    apps/bms/core/bms_model.c
    apps/bms/core/poller.c
    apps/bms/core/warnings.c
    apps/bms/core/virtual_bms.c
    apps/bms/core/snapshot_json.c
    apps/bms/core/remote.c
    apps/bms/core/power.c
    apps/bms/core/bms_link.c
)
add_library(bms_core STATIC ${BMS_CORE_SOURCES})
target_include_directories(bms_core PUBLIC apps/bms/core)
target_link_libraries(bms_core PUBLIC lier_common)
target_compile_definitions(bms_core PUBLIC DALY_CURRENT_SIGN=${BMS_CURRENT_SIGN})

# ---------------------------------------------------------------- tests
enable_testing()
add_executable(test_core apps/bms/tests/test_core.c)
target_link_libraries(test_core PRIVATE bms_core)
add_test(NAME core COMMAND test_core)

# The same tests against the opposite current sign. Only one setting is in use
# at a time, and the other would otherwise never be built.
add_library(bms_core_other_sign STATIC ${BMS_CORE_SOURCES})
target_include_directories(bms_core_other_sign PUBLIC apps/bms/core)
target_compile_definitions(bms_core_other_sign
    PUBLIC DALY_CURRENT_SIGN=${BMS_OTHER_SIGN})
target_link_libraries(bms_core_other_sign PUBLIC lier_common)
add_executable(test_core_other_sign apps/bms/tests/test_core.c)
target_link_libraries(test_core_other_sign PRIVATE bms_core_other_sign)
add_test(NAME core_other_sign COMMAND test_core_other_sign)

# Remote reporting: snapshot encoder (against the golden fixtures shared with
# the website plugin), check-in policy, and the power state machine.
add_executable(test_snapshot apps/bms/tests/test_snapshot.c)
target_link_libraries(test_snapshot PRIVATE bms_core)
target_include_directories(test_snapshot PRIVATE lib/test)
target_compile_definitions(test_snapshot PRIVATE
    FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/docs/bms/remote/fixtures")
add_test(NAME snapshot COMMAND test_snapshot)

add_executable(test_remote apps/bms/tests/test_remote.c)
target_link_libraries(test_remote PRIVATE bms_core)
target_include_directories(test_remote PRIVATE lib/test)
add_test(NAME remote COMMAND test_remote)

add_executable(test_power apps/bms/tests/test_power.c)
target_link_libraries(test_power PRIVATE bms_core)
target_include_directories(test_power PRIVATE lib/test)
add_test(NAME power COMMAND test_power)

add_executable(test_lib lib/tests/test_lib.c)
target_link_libraries(test_lib PRIVATE lier_common lier_host)
target_include_directories(test_lib PRIVATE lib/test)
add_test(NAME lib COMMAND test_lib)

add_executable(test_link lib/tests/test_link.c)
target_link_libraries(test_link PRIVATE lier_common lier_host)
target_include_directories(test_link PRIVATE lib/test)
add_test(NAME link COMMAND test_link)

# ---------------------------------------------------------------- cooler core (portable)
add_library(cooler_core STATIC
    apps/cooler/core/sevcon_tpdo.c
    apps/cooler/core/cooler_cfg.c
    apps/cooler/core/cooler.c
    apps/cooler/core/canrate_probe.c
    apps/cooler/core/alarm_state.c
    apps/cooler/core/cooler_cmd.c
    apps/cooler/core/cooler_cfg_text.c
    apps/cooler/core/backlight_policy.c
    apps/cooler/core/cooler_link.c
)
target_include_directories(cooler_core PUBLIC apps/cooler/core lib/can lib/console)
target_link_libraries(cooler_core PUBLIC lier_common)

add_executable(test_cooler
    apps/cooler/tests/test_cooler.c
    apps/cooler/tests/test_sevcon.c
    apps/cooler/tests/test_cfg.c
    apps/cooler/tests/test_statemachine.c
    apps/cooler/tests/test_canrate.c
    apps/cooler/tests/test_alarm.c
    apps/cooler/tests/test_cmd.c
    apps/cooler/tests/test_link.c
)
target_link_libraries(test_cooler PRIVATE cooler_core)
target_include_directories(test_cooler PRIVATE lib/test)
add_test(NAME cooler COMMAND test_cooler)

add_executable(test_cooler_cfg_text apps/cooler/tests/test_cfg_text.c)
target_link_libraries(test_cooler_cfg_text PRIVATE cooler_core)
target_include_directories(test_cooler_cfg_text PRIVATE lib/test)
add_test(NAME cooler_cfg_text COMMAND test_cooler_cfg_text)

add_executable(test_cooler_backlight apps/cooler/tests/test_backlight.c)
target_link_libraries(test_cooler_backlight PRIVATE cooler_core)
target_include_directories(test_cooler_backlight PRIVATE lib/test)
add_test(NAME cooler_backlight COMMAND test_cooler_backlight)

# The same parser with invalid built-in defaults: a stored fix must still apply.
add_executable(test_cooler_cfg_text_baddefaults
    apps/cooler/tests/test_cfg_text_baddefaults.c
    apps/cooler/core/cooler_cfg.c
    apps/cooler/core/cooler_cfg_text.c
)
target_compile_definitions(test_cooler_cfg_text_baddefaults PRIVATE COOLER_DEFAULT_PUMP_ON=100)
target_include_directories(test_cooler_cfg_text_baddefaults PRIVATE apps/cooler/core lib/test)
add_test(NAME cooler_cfg_text_baddefaults COMMAND test_cooler_cfg_text_baddefaults)

# The same sources with deliberately invalid built-in defaults, for `cfg reset`.
add_executable(test_cooler_baddefaults
    apps/cooler/tests/test_baddefaults.c
    apps/cooler/core/sevcon_tpdo.c
    apps/cooler/core/cooler_cfg.c
    apps/cooler/core/cooler.c
    apps/cooler/core/cooler_cmd.c
)
target_compile_definitions(test_cooler_baddefaults PRIVATE COOLER_DEFAULT_PUMP_ON=100)
target_include_directories(test_cooler_baddefaults PRIVATE
    apps/cooler/core lib/can lib/console lib/test)
target_link_libraries(test_cooler_baddefaults PRIVATE lier_common)
add_test(NAME cooler_baddefaults COMMAND test_cooler_baddefaults)

# ---------------------------------------------------------------- CM5 dashboard core
# cJSON lives only here, on the CM5 side; never in bms_core or lier_common.
include(FetchContent)
FetchContent_Declare(cjson
    GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
    GIT_TAG        v1.7.18
    GIT_SHALLOW    TRUE
)
set(ENABLE_CJSON_TEST OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UNINSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
# cJSON 1.7.18 declares cmake_minimum_required 3.0, which CMake 4 rejects.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_MakeAvailable(cjson)
unset(CMAKE_POLICY_VERSION_MINIMUM)

add_library(dash_core STATIC
    apps/dash/core/bms_decode.c
    apps/dash/core/dash_state.c
    apps/dash/core/dash_layout.c
)
target_include_directories(dash_core PUBLIC apps/dash/core)
target_link_libraries(dash_core PUBLIC bms_core cooler_core cjson)
# cJSON's headers sit in its source dir, and its target does not export them.
target_include_directories(dash_core PUBLIC ${cjson_SOURCE_DIR})

add_executable(test_dash_bms_decode apps/dash/tests/test_bms_decode.c)
target_link_libraries(test_dash_bms_decode PRIVATE dash_core)
target_include_directories(test_dash_bms_decode PRIVATE lib/test)
target_compile_definitions(test_dash_bms_decode PRIVATE
    FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/docs/bms/remote/fixtures")
add_test(NAME dash_bms_decode COMMAND test_dash_bms_decode)

add_executable(test_dash apps/dash/tests/test_dash.c)
target_link_libraries(test_dash PRIVATE dash_core)
target_include_directories(test_dash PRIVATE lib/test)
add_test(NAME dash COMMAND test_dash)

# ---------------------------------------------------------------- headless monitor
find_package(CURL REQUIRED)
add_executable(sim_headless
    apps/bms/port/sim/main_headless.c
    apps/bms/port/sim/remote_loop.c
    apps/bms/port/sim/http_curl.c
)
target_include_directories(sim_headless PRIVATE apps/bms/port/sim)
target_link_libraries(sim_headless PRIVATE bms_core lier_host CURL::libcurl)
target_compile_definitions(sim_headless PRIVATE _GNU_SOURCE)

# ---------------------------------------------------------------- node simulators (pty link)
add_executable(sim_cooler_node apps/cooler/port/sim/main_node.c)
target_link_libraries(sim_cooler_node PRIVATE cooler_core lier_host)
target_compile_definitions(sim_cooler_node PRIVATE _GNU_SOURCE)

add_executable(sim_bms_node apps/bms/port/sim/main_node.c)
target_link_libraries(sim_bms_node PRIVATE bms_core lier_host)
target_compile_definitions(sim_bms_node PRIVATE _GNU_SOURCE)

# ---------------------------------------------------------------- GUI simulator
find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL2 IMPORTED_TARGET sdl2)
    endif()
endif()

# ---------------------------------------------------------------- LVGL + dashboard screen
# Shared by the SDL simulators and the CM5 Linux port.
option(DASH_LINUX "Build lier-dash, the CM5 DRM/KMS + evdev dashboard (needs libdrm-dev)" OFF)
if(DASH_LINUX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DRM REQUIRED IMPORTED_TARGET libdrm)
endif()

if(SDL2_FOUND OR DASH_LINUX)
    include(FetchContent)
    FetchContent_Declare(lvgl
        GIT_REPOSITORY https://github.com/lvgl/lvgl.git
        GIT_TAG        v9.5.0
        GIT_SHALLOW    TRUE
    )
    # Our lv_conf.h lives in tools/, shared by both simulators. LVGL 9.5 takes a directory
    # here; older 9.x took a file path in LV_CONF_PATH, so set both.
    set(LV_BUILD_CONF_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tools CACHE STRING "" FORCE)
    set(LV_CONF_PATH ${CMAKE_CURRENT_SOURCE_DIR}/tools/lv_conf.h
        CACHE STRING "" FORCE)
    FetchContent_MakeAvailable(lvgl)

    if(DASH_LINUX)
        # lv_conf.h switches the DRM and evdev drivers on for this define; every
        # consumer of lvgl must see it, so it is PUBLIC.
        target_compile_definitions(lvgl PUBLIC LIER_LV_LINUX)
        target_link_libraries(lvgl PUBLIC PkgConfig::DRM)
    endif()

    set(COOLER_UI_SOURCES
        apps/cooler/ui/ui_cooler.c
        apps/cooler/ui/gauge.c
        apps/cooler/ui/status_row.c
        apps/cooler/ui/page_detail.c
        apps/cooler/ui/alarm_ui.c
        apps/cooler/ui/fonts/font_cooler_digits_180.c
    )

    # The CM5 dashboard screen: LVGL only, no SDL. The cooler UI and the BMS
    # number formatting are compiled in; the 1-bit BMS pages are not.
    add_library(dash_ui STATIC
        apps/dash/ui/dash_ui.c
        apps/dash/ui/bms_battery.c
        apps/dash/ui/bms_centre.c
        apps/bms/ui/ui_fmt.c
        ${COOLER_UI_SOURCES}
    )
    target_include_directories(dash_ui PUBLIC apps/dash/ui apps/cooler/ui apps/bms/ui)
    target_link_libraries(dash_ui PUBLIC dash_core lvgl m)
    target_compile_definitions(dash_ui PUBLIC LV_LVGL_H_INCLUDE_SIMPLE)

    # The loop shared by sim_dash and lier-dash: links, console, tick, screen update.
    add_library(dash_loop STATIC apps/dash/port/dash_loop.c)
    target_include_directories(dash_loop PUBLIC apps/dash/port)
    target_link_libraries(dash_loop PUBLIC dash_ui lier_host)
    target_compile_definitions(dash_loop PRIVATE _GNU_SOURCE)
endif()

if(SDL2_FOUND)
    add_executable(sim
        apps/bms/port/sim/main_sim.c
        apps/bms/ui/fonts/fixed_6x13.c
        apps/bms/ui/fonts/fixed_6x13b.c
        apps/bms/ui/fonts/fixed_7x14.c
        apps/bms/ui/fonts/fixed_7x14b.c
        apps/bms/ui/fonts/fixed_9x15.c
        apps/bms/ui/fonts/fixed_9x15b.c
        apps/bms/ui/fonts/fixed_10x20.c
        apps/bms/ui/fonts/fixed_10x20b.c
        apps/bms/ui/fonts/fixed_6x13b_2x.c
        apps/bms/ui/ui.c
        apps/bms/ui/ui_fmt.c
        apps/bms/ui/page_overview.c
        apps/bms/ui/page_pack.c
        apps/bms/ui/page_cells.c
    )
    target_include_directories(sim PRIVATE apps/bms/port/sim apps/bms/ui apps/bms/ui/fonts)
    # The SDL display lives in lier_host but needs LVGL and SDL.
    target_sources(lier_host PRIVATE lib/host/sdl_display.c)
    target_compile_definitions(lier_host PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
    target_link_libraries(lier_host PUBLIC lvgl)
    if(TARGET PkgConfig::SDL2)
        target_link_libraries(lier_host PUBLIC PkgConfig::SDL2)
    else()
        target_include_directories(lier_host PUBLIC ${SDL2_INCLUDE_DIRS})
        target_link_libraries(lier_host PUBLIC ${SDL2_LIBRARIES})
    endif()
    target_link_libraries(lier_host PUBLIC m)

    target_link_libraries(sim PRIVATE bms_core lier_host lvgl)
    target_compile_definitions(sim PRIVATE _GNU_SOURCE LV_LVGL_H_INCLUDE_SIMPLE)
    if(TARGET PkgConfig::SDL2)
        target_link_libraries(sim PRIVATE PkgConfig::SDL2)
    else()
        target_include_directories(sim PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(sim PRIVATE ${SDL2_LIBRARIES})
    endif()
    target_link_libraries(sim PRIVATE m)

    add_executable(sim_cooler apps/cooler/port/sim/main_sim.c ${COOLER_UI_SOURCES})
    target_include_directories(sim_cooler PRIVATE apps/cooler/ui apps/cooler/port/sim)
    target_link_libraries(sim_cooler PRIVATE cooler_core lier_host lvgl m)
    target_compile_definitions(sim_cooler PRIVATE _GNU_SOURCE LV_LVGL_H_INCLUDE_SIMPLE)
    if(TARGET PkgConfig::SDL2)
        target_link_libraries(sim_cooler PRIVATE PkgConfig::SDL2)
    else()
        target_include_directories(sim_cooler PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(sim_cooler PRIVATE ${SDL2_LIBRARIES})
    endif()

    # Cooler UI instances on a dummy display (no SDL, no output).
    add_executable(test_cooler_ui apps/cooler/tests/test_ui_two.c ${COOLER_UI_SOURCES})
    target_include_directories(test_cooler_ui PRIVATE apps/cooler/ui lib/test)
    target_link_libraries(test_cooler_ui PRIVATE cooler_core lvgl m)
    target_compile_definitions(test_cooler_ui PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
    add_test(NAME cooler_ui COMMAND test_cooler_ui)

    add_executable(test_dash_ui apps/dash/tests/test_dash_ui.c)
    target_include_directories(test_dash_ui PRIVATE lib/test)
    target_link_libraries(test_dash_ui PRIVATE dash_ui)
    add_test(NAME dash_ui COMMAND test_dash_ui)

    add_executable(sim_dash apps/dash/port/sim/main_dash.c)
    target_link_libraries(sim_dash PRIVATE dash_loop dash_ui lier_host lvgl m)
    target_compile_definitions(sim_dash PRIVATE _GNU_SOURCE LV_LVGL_H_INCLUDE_SIMPLE)
else()
    message(WARNING "SDL2 not found - the GUI simulator will not be built. "
                    "Install it with: sudo apt install libsdl2-dev")
endif()

# ---------------------------------------------------------------- CM5 Linux port
if(DASH_LINUX)
    add_executable(lier-dash apps/dash/port/linux/main_dash.c)
    target_link_libraries(lier-dash PRIVATE dash_loop dash_ui lier_host lvgl m)
    target_compile_definitions(lier-dash PRIVATE _GNU_SOURCE LV_LVGL_H_INCLUDE_SIMPLE)
endif()
