# System architecture

How the winch's electronics fit together once the dashboard moves to a
Raspberry Pi CM5. This replaces the single "ESP32 BMS display" hub of the
earlier drawing, which was display, web hub, BMS aggregator and CAN bridge in
one box.

Status: **target design, decided 2026-11-11.** None of it is built yet beyond
what `apps/bms` and `apps/cooler` already do. Open points are listed at the
end.

## The rule

**The CM5 is a display and a control panel, and nothing else. The winch works
the same with the CM5 unplugged, crashed or still booting.**

Everything the winch needs - cooling, and the battery as the winch controller
sees it - lives on ESP32-P4s. The CM5 shows what they
report and passes on what the operator asks for. Every rule in
[Fail-safe rules](#fail-safe-rules) follows from this one.

## Nodes

```
                 Sevcon L      Sevcon R
                    |             |
  ==================+=============+================+=============+===========  main CAN 500 kbit/s
        |                 |                        |             |
  P4 cooling L      P4 cooling R              Controller     Arduino UNO
  (listen-only)     (listen-only)             Sonke          cable distributor
   pump, fan,        pump, fan,                   ^
                                                  | 0x355 / 0x356 (Victron BMS frames)
        |                 |                        |
        |                 |                   P4 BMS --TWAI1--+-- xcvr 1 -- CAN 250k -- Daly #1 -- uart -- pack 1
        |                 |                     |             +-- xcvr 2 -- CAN 250k -- Daly #2 -- uart -- pack 2
        |                 |                     |             +-- xcvr 3 -- CAN 250k -- Daly #3 -- uart -- pack 3
        |                 |                     |
        | RS-422          | RS-422              | RS-422
        |                 |                     |
      UART2             UART4                 UART0
  +---------------------------------------------------+
  |  CM5   LVGL dashboard (DRM/KMS)                   |-- USB -- touchpad
  |                                                   |-- HDMI/DSI -- wide dashboard screen
  +---------------------------------------------------+

  P4 BMS -- Wi-Fi (ESP32-C5 on the board) -- BMS web UI, club website reporting
```

| Node | Does | Needs the CM5 |
|---|---|---|
| **P4 cooling L** | Reads Sevcon L's motor temperature (TPDO2, `0x281`) on the main bus, runs pump and fan. | No |
| **P4 cooling R** | Same for Sevcon R (`0x282`). Same firmware, side chosen in NVS. | No |
| **P4 BMS** | Polls the three Dalys, builds the bank model, sends the Victron BMS frames to the winch controller on the main bus. Serves the BMS web UI and reports to the club website over Wi-Fi, also with the winch switched off, running from the battery. | No |
| **CM5** | Wide dashboard with USB touch. | - |

The P4 has no radio, so the BMS P4 sits on a board that carries an ESP32-C5
for Wi-Fi (reached through `esp_wifi_remote`). Reporting lives on the BMS P4
rather than the CM5 so the club website keeps getting battery data while the
winch, and with it the CM5, is off. It connects through the club's Wi-Fi
router.

The two cooling controllers stay separate for redundancy: one failing does not
take the other side with it. Neither depends on the BMS P4.

All three P4s are headless. The display code in `apps/cooler/port/esp32p4`
(panel, backlight dimming, LVGL) is not part of the production build any more;
its UI moves to the CM5.

## Buses

### Main CAN, 500 kbit/s

Sevcon L and R, Controller Sonke, the Arduino UNO cable distributor, the two
cooling P4s and the BMS P4.

New traffic from this design is only the BMS P4's `0x355`/`0x356`, once a
second (see [core-design.md](bms/core-design.md#the-virtual-bms)). In CANopen
terms those IDs are RPDO2 of nodes `0x55`/`0x56`; nothing on the bus is known
to use them, but check against the Sevcon and Sonke configurations.

The cooling P4s stay **listen-only**: everything they report goes to the CM5
over serial, so they never transmit on the vehicle bus. The CM5 is **not** on
this bus at all.

That leaves the BMS P4 as the only node of this design that transmits on the
vehicle bus, so a misbehaving BMS P4 is the one way this design can disturb
the winch. The CAN error handling (error passive, then bus-off) limits the
damage. **Accepted risk**, decided 2026-11-11.

**Winch off, BMS P4 still running.** The BMS P4 runs from the battery and keeps
sending `0x355`/`0x356` with every other node unpowered. Nothing acknowledges
the frames, so the controller retransmits each one without end: it goes error
passive and stays there (an unacknowledged frame does not drive it to bus-off),
and the bus is busy with nobody on it. This is a **normal state**, not a fault:

- the firmware must not treat error passive or a full TX queue as an error to
  report or reset over, and must never block on sending;
- the pending frame is acknowledged as soon as another node powers up, and the
  next ones follow normally;
- the cost is the transceiver driving the bus most of the time, some tens of
  mA from the battery. If the standby measurement says that matters, stop the
  Victron frames while no other node has been heard for a few seconds.

`COOLER_DEFAULT_CAN_BITRATE` is still 250000 and must become 500000 (or the
bus probe left on auto).

### Daly buses, 250 kbit/s, one per pack

Each Daly sits on its own point-to-point bus with its own transceiver at the
BMS P4. The P4 has three TWAI controllers:

| Controller | Use |
|---|---|
| TWAI0 | Main bus, 500 kbit/s, permanently attached. |
| TWAI1 | Daly #1, #2 and #3, switched between three transceivers. |
| TWAI2 | Spare. |

TWAI1 is switched the way the S3 display already moves its one controller to
the Victron transceiver (`apps/bms/port/esp32/main/bms_can.c`). It is an easier
case than that one:

- The poller already talks to one pack at a time, round-robin, one request
  every 40 ms ([daly-can-protocol.md](bms/hardware/daly-can-protocol.md#polling-strategy)).
  Selecting a pack becomes "route TWAI1 to that pack's transceiver" instead of
  "address the request to that pack".
- A Daly only speaks when asked, so nothing is lost on the buses that are not
  selected.
- All three buses run at 250 kbit/s, so a switch only changes the pin routing,
  not the bit timing. Whether IDF 5.5's TWAI driver allows rerouting the pins
  without reinstalling it is to be tried; reinstalling, as the S3 does, works
  regardless.
- Switch only after the request's replies are in. The longest, `0x95`, is up to
  16 frames, about 8 ms at 250 kbit/s, well inside the 40 ms slot.

Wiring rules, from the S3's experience
([wiring.md](bms/hardware/wiring.md#second-bus-for-the-victron-frames)):

- **Every transceiver's `R` to its own GPIO.** Only the selected one is routed
  into the controller. Never join two `R` outputs: two push-pull drivers on one
  net already killed one transceiver.
- **Every `D` with a 10k pull-up to 3V3**, and held high (recessive) by the
  firmware while that bus is not selected (`hold_recessive()`).
- **Each bus its own twisted pair**, 120 ohm at both ends.

The BMS P4 therefore needs four CAN transceivers (8 GPIOs) and one UART for
the CM5; see [Node hardware](#node-hardware).

## CM5 links

One serial link per P4, point to point. No P4 relays another's data, so the
three stay independent of each other, and the CM5 cannot disturb the vehicle
bus.

| P4 | CM5 UART | CM5 GPIO TX / RX | Overlay |
|---|---|---|---|
| BMS | UART0 | 14 / 15 | `dtoverlay=uart0-pi5` |
| Cooling L | UART2 | 4 / 5 | `dtoverlay=uart2-pi5` |
| Cooling R | UART4 | 12 / 13 | `dtoverlay=uart4-pi5` |

UART1 (GPIO 0/1) clashes with the IO board's ID EEPROM and UART3 (GPIO 8/9)
with SPI0, so those are left alone. UART3 is the spare if a fourth link is
ever needed. Touch is USB and the screen is HDMI or DSI, so neither takes GPIOs.

**Physical layer: plain 3.3 V UART by default, RS-422 where needed.** Both
ends are 3.3 V, so TX to RX, RX to TX and GND is enough while the cables are
short (about a metre or less) and the boards share one 5 V supply and ground.
A link that runs further through the harness, past the Sevcons and the pump
and fan motors, or between boards with separate supplies, gets an RS-422
module at each end: differential signalling rides out the noise and the
ground offset. The choice is per link and changes no firmware. RS-422 modules
must be 3.3 V parts (MAX3490, SN65HVD33); the common MAX490 modules run on 5 V
and put 5 V on the P4's RX pin.

On the P4 side the link is a UART of its own, not the console. The ESP-IDF
console stays on USB for bring-up and service.

## Node hardware

**No custom PCB.** Every node is an off-the-shelf ESP32-P4 board plus
ready-made modules, joined by wires. A 5 V supply is available on the winch.

**Board: Waveshare ESP32-P4-NANO-WIFI6-DB**, the same for all three nodes, so
one spare fits anywhere. It carries an ESP32-C5-MINI-1U (Wi-Fi 6, 2.4 and
5 GHz) with an **external antenna** connector, which the BMS node needs to
reach the club router from inside the winch; the cooling nodes leave it
unused. The plain ESP32-P4-NANO (ESP32-C6) works too, but check its antenna
before relying on it in a closed box.

| Part | BMS node | Cooling node | Notes |
|---|---|---|---|
| ESP32-P4-NANO-WIFI6-DB | 1 | 1 | 5 V in through the header or the PoE power input. |
| CAN transceiver module, 3.3 V | 4 | 1 | SN65HVD230, TJA1051T/3 or TCAN1042V. Not TJA1050: 5 V. |
| ULN2003 driver module | - | 1 | Drives the existing pump and fan relays. |
| RS-422 module, 3.3 V | 0 or 1 | 0 or 1 | Only on a link that needs it, see [CM5 links](#cm5-links). Plus one at the CM5 end. |

### Pin plan

From Waveshare's GPIO allocation table for the WIFI6-DB: GPIO2-5, 20-27,
32-33 and 46-48 go to the header with nothing else on them. GPIO24-27 are the
second USB port's pins and GPIO2-5 the pad JTAG, both unused here (debugging
goes over the USB-C port). Avoided: GPIO0-1 (32 kHz crystal), 6 and 14-19
(the C5), 7-8 (I2C), 9-13 (audio), 28-31, 34-35 and 49-52 (Ethernet), 36
(strapping), 37-38 (UART0, the USB console), 39-45 (SD card), 53-54. **Check
every pin against the board's pin diagram before wiring.**

| Signal | BMS node | Cooling node |
|---|---|---|
| Main bus CAN TX / RX (TWAI0) | GPIO20 / GPIO21 | GPIO20 / GPIO21 |
| Daly #1 transceiver D / R | GPIO22 / GPIO23 | - |
| Daly #2 transceiver D / R | GPIO32 / GPIO33 | - |
| Daly #3 transceiver D / R | GPIO46 / GPIO47 | - |
| CM5 link UART TX / RX | GPIO2 / GPIO3 | GPIO2 / GPIO3 |
| Pump (ULN2003 IN1) | - | GPIO22 |
| Fan (ULN2003 IN2) | - | GPIO23 |
| Spare | GPIO4, 5, 48, 24-27 | the rest |

TWAI1 is routed in turn to one Daly pair at a time; the other two D pins are
driven high as GPIOs.

### Wiring with modules

- **3.3 V modules only.** No P4 pin is 5 V tolerant: no TJA1050 CAN modules,
  no MAX490 RS-422 modules. Power the CAN modules from the board's 3V3.
- **Termination resistors.** Most CAN modules come with 120 ohm fitted. Keep
  it on the three Daly modules (each Daly bus is terminated at both ends);
  remove it on the main-bus modules unless that node is at an end of the bus.
- **D pull-ups.** Solder a 10k from D to 3V3 on each Daly module (and the
  BMS node's main-bus module), unless the transceiver's datasheet shows an
  internal pull-up on D, so the bus stays recessive while the P4 is in reset.
- **One wire per R.** Each Daly module's R has its own wire to its own GPIO;
  never join two.
- **Connectors.** No loose Dupont jumpers: crimped housings with latches
  (JST-XH or similar), or soldered, glued and strain-relieved.
- **Ground.** P4, modules, ULN2003 and relay coil supply share one ground.

### Link protocol (proposal)

Newline-delimited JSON, one message per line, both directions, 115200 baud to
start with.

- **P4 to CM5, unasked, periodic.** The BMS P4 sends the bank snapshot once a
  second in the format the club website already takes
  ([remote-protocol.md](bms/remote-protocol.md), `apps/bms/core/snapshot_json.c`),
  about 1.5 kB, the same document it sends the club website, so the CM5 can
  show it with the same parser. The CM5 does not forward it. The cooling
  P4s send their state (temperatures, outputs, alarm, mode) a few times a
  second.
- **CM5 to P4: commands**, the same ones the console takes today
  (`cfg set <key> <value>`, `out pump|fan on|off|auto`, `status`; see
  `apps/cooler/core/cooler_cmd.h`), carried with an id the reply echoes.
- **Heartbeat** both ways, so each end can show the other as gone.

A line that does not parse is dropped. The periodic data makes a lost line
harmless, and a command whose reply does not come is reported as failed on
the screen, not retried blindly. Text keeps the link readable with a terminal
on the cable; if a CRC proves necessary it goes at the end of the line.

## Fail-safe rules

1. **No P4 waits for the CM5.** Not at boot, not later. A missing CM5
   heartbeat is shown nowhere but on the CM5 itself, and changes no P4's
   behaviour.
2. **Every command from the CM5 expires.** Manual overrides already time out
   (`COOLER_DEFAULT_OVERRIDE_MS`, 10 min). A future command that changes
   behaviour gets the same treatment.
3. **Settings live on the P4.** A setting changed on the dashboard is written
   to the P4's NVS by the P4; the CM5 holds no setting a P4 needs.
4. **Alarms are shown on the CM5 only.** No node sounds a buzzer or lamp, for
   cooling or for the battery. With the screen off nobody is warned, and that is
   accepted (2026-11-11): the cooling P4s force pump and fan ON on every fault
   they can see, each Daly cuts off its own pack, and the Victron frames carry
   no alarm (`0x35A`) or limits (`0x351`). The screen shows alarms and can
   acknowledge them.
5. **The winch controller's battery data comes from the BMS P4 only.** With no
   pack online the Victron frames stop and the controller times the battery
   out, as today.
6. **The cooling controllers do not depend on the BMS P4,** or on each other.
   L and R do not watch each other either: each side looks after itself.
7. **A dead cooling P4 means cooling ON.** The firmware already forces pump and
   fan ON for every fault it can see (stale or missing temperature, bus-off,
   bad config). This rule covers the ones it cannot: no power, held in reset,
   a boot loop, a hang until the task watchdog reboots it. See
   [Dead P4, cooling on](#dead-p4-cooling-on).

### Dead P4, cooling on

Pump and fan are already switched by relays on the winch. The P4 drives each
relay coil through a ULN2003 channel (low side), and the pump or fan is wired
through the relay's **normally closed** contact. A P4 output pin is undriven
whenever the firmware is not running it - unpowered, in reset, through ROM
boot - and a ULN2003 input left floating is off. So undriven means coil off,
contact closed, pump or fan running:

| P4 state | Pin | ULN2003 | Relay coil | Pump / fan |
|---|---|---|---|---|
| Running, cooling OFF | high | on | energised | off |
| Running, cooling ON | low | off | off | on |
| Unpowered, reset, ROM boot, boot loop | floating | off | off | on |
| Hung | - | - | - | task watchdog reboots it within 5 s, then as the row above |

- The firmware needs no change: set `COOLER_PUMP_ACTIVE_LOW` and
  `COOLER_FAN_ACTIVE_LOW` (pin low = on). The output is driven OFF first thing
  at boot, as today.
- **No pull-down needed.** The ULN2003's own input resistors keep a floating
  input off. A relay or MOSFET module put in its place must do the same; not
  a "low-level trigger" opto relay module on 5 V, which a 3.3 V high does not
  switch off cleanly, and not an IRF520 module, which 3.3 V does not switch on.
- **ULN2003 wiring.** Each output to the low side of a relay coil, the coil's
  high side to the coil supply, the module's COM to the coil supply too (its
  built-in flyback diodes need that), GND to the P4's ground.
- **To check on the existing relays** (open point): they must have a normally
  closed contact (terminal 87a on a 5-pin automotive relay; a 4-pin relay has
  none and has to be swapped); their coil must be switched on the ground side,
  or the wiring changes; and the coil must be rated for continuous duty, see
  the cost below.
- **Supplies.** The relay coil may share the P4's supply: losing it closes the
  contact and the load runs, the safe side. The *load's* supply must not: put
  pump and fan behind their own fuse, or a blown P4 fuse stops them too.
- **Cost:** pump and fan run for the second or so between power-up and the
  firmware taking the pins, then the boot grace holds them off until the first
  Sevcon frame. A relay coil is energised whenever the side is cool, which is
  most of the time; check the coil current against the supply.
- What this does not cover: firmware that runs, feeds the watchdog and still
  drives the wrong level. That is what the core's tests are for.

## What changes in the code

| Where | Change |
|---|---|
| `apps/cooler` | Headless P4 build (no panel, backlight, LVGL); side setting in NVS; serial link to the CM5; default bitrate 500 kbit/s; outputs active low by default (dead P4 = cooling on). |
| `apps/bms` | New headless `port/esp32p4`: TWAI1 switched over three transceivers, Victron frames on TWAI0 at 500 kbit/s, serial link to the CM5, Wi-Fi through the C5 with the web UI and club website reporting carried over from the S3 port. `core/` should not need to change. |
| new CM5 port | LVGL on Linux (DRM/KMS, evdev touch) reusing `apps/bms/ui` and `apps/cooler/ui`; reads the three serial links. No reporting of its own. |

## Open points

- **Pin plan.** Taken from Waveshare's GPIO table for the WIFI6-DB; check it
  against the board's pin diagram, and on the bench, before wiring the winch.
- **Existing pump and fan relays.** Normally closed contact (87a), coil
  switched on the ground side, rated for continuous duty. See
  [Dead P4, cooling on](#dead-p4-cooling-on).
- **Firmware updates once installed.** The BMS node can update over Wi-Fi.
  The cooling nodes only have USB, unless updates go through the CM5 over the
  serial link.
- **Victron receiver.** The design assumes Controller Sonke is the controller
  that reads `0x355`/`0x356` and that it is on the main bus at 500 kbit/s.
  Confirm, and confirm nothing else uses those IDs.
- **Sevcon data on the dashboard.** The CM5 sees the vehicle only through the
  P4s. Anything beyond motor temperature (speed, current) means a cooling P4
  decodes and forwards it.
- **BMS P4 power from the battery.** It has to keep running with the winch
  off, so it is fed from the battery bank, not the switched winch supply.
  Open: the converter from bank voltage to 5 V, the standby draw (P4, C5 and
  transceivers) against the bank's capacity over a week or two parked, and
  that polling keeps the Dalys awake
  ([daly-can-protocol.md](bms/hardware/daly-can-protocol.md#sleep-and-wake-up)).
  A slower poll and report rate while the winch is off may be needed.
- **Link protocol details.** Message fields, rates and baud rate are a
  proposal until the first port implements them.
