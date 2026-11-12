# CM5 dashboard simulation

`sim_dash` is the desktop build of the CM5 dashboard. It reads the node
simulators over ptys, so the same link code runs as on the CM5.

Build (large builds go under `~/tmp/lier-builds`, never `/tmp`):

    cmake -S . -B ~/tmp/lier-builds/dash-sim
    cmake --build ~/tmp/lier-builds/dash-sim -j8

Run everything with one command (needs `vcan0`; `tools/setup-vcan.sh` creates it):

    tools/run-dash-sim.sh                       # window; the terminal is the console
    SHOTS=dir tools/run-dash-sim.sh             # scripted run, PPM screenshots in dir
    FAILTEST=dir tools/run-dash-sim.sh          # kill cooler L, restart it, send a command

`BUILD=<dir>` selects another build directory. The script starts `daly_sim.py`,
`sevcon_sim.py --node both`, `sim_bms_node` and two `sim_cooler_node`s with their
links at `$XDG_RUNTIME_DIR/lier-{bms,cool-l,cool-r}`, and stops all of them on exit.

`sim_dash [--res 1920x720] [--zoom N] --bms PATH --cool-l PATH --cool-r PATH`
A link without a path stays down; a link that disappears is reopened every second.
The mouse is the touch screen: tap a gauge or the centre, long-press the centre.
A long press on a gauge steps that side's pump + fan mode: auto, manual ON,
manual OFF, auto again (while TOO HOT, manual ON goes straight back to auto).
The dashboard sends `out on|off|auto` to the node and shows the mode the node
reports. Without a signal (link lost, stale or faulty temperature, bus off)
the press does nothing: the node keeps pump and fan ON in auto.

Console on stdin: `l <cmd>`, `r <cmd>`, `b <cmd>` send a command to cooling L,
cooling R or the BMS node, and print `rc=<n> <text>` when the reply arrives, or
`timeout` after 2 s. For example `l out on`. The BMS node has no commands,
so `b <cmd>` answers with an unknown-command code.

`SIM_SCRIPT` keys: `l` / `r` tap left / right, `c` tap centre, `C` long press on the centre,
`L` / `R` long press on the left / right gauge.
`SIM_SHOT_DIR` and `SIM_QUIT_MS` work as in the other simulators.

# CM5 build and bench (`lier-dash`)

`lier-dash` is the same dashboard on the CM5: LVGL's DRM/KMS display and an
evdev touch panel, with the loop of `sim_dash` (`apps/dash/port/dash_loop.c`).
The resolution is the DRM mode (no `--res`).

    lier-dash --drm /dev/dri/card1 --touch /dev/input/by-id/<usb-touch> \
              --bms /dev/ttyAMA0 --cool-l /dev/ttyAMA2 --cool-r /dev/ttyAMA4

The stdin console (`l|r|b <cmd>`) works over SSH. With stdin at EOF (systemd) it
turns itself off. SIGTERM stops the loop; a display stuck in a page flip is ended by a 2 s alarm.

## Build

    sudo apt install build-essential cmake pkg-config libdrm-dev git
    cmake -S . -B ~/tmp/lier-builds/dash-linux -DDASH_LINUX=ON
    cmake --build ~/tmp/lier-builds/dash-linux -j4 --target lier-dash
    sudo install ~/tmp/lier-builds/dash-linux/lier-dash /usr/local/bin/

`-DDASH_LINUX=ON` adds `LIER_LV_LINUX` to LVGL, which switches the DRM and evdev
drivers on in `tools/lv_conf.h`. SDL2 is not needed for this build. Without the
option nothing changes.

## UARTs (`/boot/firmware/config.txt`)

One link per node, 115200 8N1, no flow control:

    dtoverlay=uart0-pi5       # GPIO14/15 -> BMS node,       /dev/ttyAMA0
    dtoverlay=uart2-pi5       # GPIO4/5   -> cooling L node, /dev/ttyAMA2
    dtoverlay=uart4-pi5       # GPIO12/13 -> cooling R node, /dev/ttyAMA4

Reboot and check `ls /dev/ttyAMA*`. The overlay names and the
device numbers are from the Raspberry Pi 5 / CM5 overlay list and have not
been checked on hardware; `dtoverlay -a | grep uart` lists what the image has.
If a login console is on one of the ports, turn it off (`raspi-config`, serial
console off). Cross the wires: CM5 TX to node RX and CM5 RX to node TX, common
ground, both 3.3 V. Node pins: BMS firmware TX GPIO2 / RX GPIO1 (Kconfig
`LIER_CM5_LINK_TX_GPIO` / `LIER_CM5_LINK_RX_GPIO`); cooling nodes TX GPIO12 /
RX GPIO13. With `BMS_VICTRON_SEPARATE_BUS=y` the BMS RX defaults to -1 (TX-only),
because GPIO1 is then the Victron RX.

## Service

    sudo useradd --system --no-create-home --shell /usr/sbin/nologin \
         -G video,input,dialout lier-dash
    sudo install -m 644 apps/dash/port/linux/lier-dash.service /etc/systemd/system/
    sudo install -m 644 apps/dash/port/linux/lier-dash.conf.example /etc/lier-dash.conf
    sudoedit /etc/lier-dash.conf        # the real card number and touch device
    sudo systemctl daemon-reload
    sudo systemctl enable --now lier-dash
    journalctl -u lier-dash -f

The unit runs as user `lier-dash` (groups video, input, dialout), reads its
arguments from `/etc/lier-dash.conf`, and has `Restart=always`, `RestartSec=1`.
The DRM device needs no other desktop on the display; stop any display manager
first (`sudo systemctl disable --now lightdm` or similar).

## Bench check (pending hardware, not yet done)

1. Enable the UARTs as above and reboot; the three `/dev/ttyAMA*` exist.
2. Connect a USB-serial adapter to a workstation as the node there, and run
   `sim_cooler_node vcan0 --link /dev/ttyUSB0` (with `sevcon_sim.py`), wired to
   the CM5 port of cooling L.
3. Start `lier-dash` by hand (or the service). The cooling L gauge shows live data.
4. Tap the gauges and the centre; long-press the centre (600 ms) for the detail view.
5. Pull the cable: the gauge shows NO DATA within 3 s. Reconnect: it recovers within a second or so.
6. `sudo systemctl kill -s TERM lier-dash`: it stops at once and restarts after 1 s.

## BMS node link (ESP32-S3 firmware)

With `CONFIG_LIER_CM5_LINK` (default y) the BMS firmware sends one `bms` line a
second, plus `hello`, on UART1 (115200 8N1). Default pins, set in menuconfig
under "Daly BMS monitor": TX = GPIO2 (P1 pin 9, `LIER_CM5_LINK_TX_GPIO`),
RX = GPIO1 (P1 pin 7, `LIER_CM5_LINK_RX_GPIO`). The build fails on a `_Static_assert`
if either pin equals the CAN, button or (with a second bus) Victron pins. With
`BMS_VICTRON_SEPARATE_BUS=y` the RX default is -1 (TX-only), as GPIO1 is then the
Victron RX.
Share a ground with the CM5. 3.3 V logic.

### Bench check (pending hardware, not yet done)

1. Flash the S3. Connect GPIO2 to the RX of a USB-serial adapter (and GND).
2. On the workstation: `sim_dash --bms /dev/ttyUSB0`. The screen shows the real bank.
3. Unplug the adapter: the S3's screen and the Victron frames carry on unchanged.
