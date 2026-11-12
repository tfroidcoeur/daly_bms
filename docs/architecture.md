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
sees it - lives on three ESP32-S3 nodes: two for cooling and one for the
battery. The CM5 shows what they
report and passes on what the operator asks for. Every rule in
[Fail-safe rules](#fail-safe-rules) follows from this one.

## Nodes

```
                 Sevcon L      Sevcon R
                    |             |
  ==================+=============+================+=============+===========  main CAN 500 kbit/s
        |                 |                        |             |
  S3 cooling L      S3 cooling R              Controller     Arduino UNO
  (listen-only)     (listen-only)             Sonke          cable distributor
   pump, fan,        pump, fan,                   ^
                                                  | 0x355 / 0x356 (Victron BMS frames)
        |                 |                        |
        |                 |                   S3 BMS --TWAI---+-- xcvr 1 -- CAN 250k -- Daly #1 -- uart -- pack 1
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

  S3 BMS -- Wi-Fi (built in, PCB antenna) -- BMS web UI, club website reporting
  S3 BMS: one TWAI controller, switched between the main-bus transceiver and
          the three Daly transceivers
```

| Node | Does | Needs the CM5 |
|---|---|---|
| **S3 cooling L** | Reads Sevcon L's motor temperature (TPDO2, `0x281`) on the main bus, runs pump and fan. | No |
| **S3 cooling R** | Same for Sevcon R (`0x282`). Same firmware, side chosen in NVS. | No |
| **S3 BMS** | Polls the three Dalys, builds the bank model, sends the Victron BMS frames to the winch controller on the main bus. Serves the BMS web UI and reports to the club website over Wi-Fi, also with the winch switched off, running from the battery. | No |
| **CM5** | Wide dashboard with USB touch. | - |

The BMS node is an ESP32-S3 on a WROOM module with a PCB antenna, the same
chip and module the current BMS screen runs on. Wi-Fi is built in, and the
current screen's onboard antenna already holds a solid connection to the club
router from roughly the same spot. The node must not go in a metal box.
Reporting lives on the BMS node rather than the CM5 so the club website keeps
getting battery data while the winch, and with it the CM5, is off.

The two cooling controllers stay separate for redundancy: one failing does not
take the other side with it. Neither depends on the BMS node.

All three nodes are headless. The display code in `apps/cooler/port/esp32p4`
(panel, backlight dimming, LVGL) is not part of the production build any more;
its UI moves to the CM5.

## Buses

### Main CAN, 500 kbit/s

Sevcon L and R, Controller Sonke, the Arduino UNO cable distributor, the two
cooling nodes and the BMS node.

New traffic from this design is only the BMS node's `0x355`/`0x356`, once a
second (see [core-design.md](bms/core-design.md#the-virtual-bms)). In CANopen
terms those IDs are RPDO2 of nodes `0x55`/`0x56`; nothing on the bus is known
to use them, but check against the Sevcon and Sonke configurations.

The cooling nodes stay **listen-only**: everything they report goes to the CM5
over serial, so they never transmit on the vehicle bus. The CM5 is **not** on
this bus at all.

That leaves the BMS node as the only node of this design that transmits on the
vehicle bus, so a misbehaving BMS node is the one way this design can disturb
the winch. The CAN error handling (error passive, then bus-off) limits the
damage. **Accepted risk**, decided 2026-11-11.

**Winch off, BMS node still running.** The BMS node runs from the battery and keeps
sending `0x355`/`0x356` with every other node unpowered. Nothing acknowledges
the frames. The node's one controller only visits the main bus for a slot of
at most 5 ms a second (see [Daly buses](#daly-buses-250-kbits-one-per-pack)),
and whatever is still unacknowledged when the slot ends is dropped, not
retransmitted for ever. `twai_link_send_victron()` in
`apps/bms/port/esp32/main/bms_can.c` already works this way and logs once
every 60 unanswered slots. This is a **normal state**, not a fault:

- the firmware must not treat an unanswered slot as an error to report or
  reset over, and a slot never takes longer than its 5 ms;
- once another node powers up, the next slot's frames are acknowledged
  normally;
- the transceiver drives the bus for at most 5 ms a second, so the battery
  cost is negligible.

`COOLER_DEFAULT_CAN_BITRATE` is still 250000 and must become 500000 (or the
bus probe left on auto).

### Daly buses, 250 kbit/s, one per pack

Each Daly sits on its own point-to-point bus with its own transceiver at the
BMS node. The S3 has one TWAI controller, which it switches between four
transceivers:

| Transceiver | Bit rate | Controller attached |
|---|---|---|
| Main bus | 500 kbit/s | Once a second, for a slot of at most 5 ms, to send `0x355`/`0x356`. |
| Daly #1, #2, #3 | 250 kbit/s | In turn, for one Daly request and its reply at a time. |

The current S3 screen already switches its one controller between two
transceivers, the pack bus and the Victron bus
(`apps/bms/port/esp32/main/bms_can.c`). This design takes the same switching
to four.

**Timing.**

- **Daly to Daly.** The poller already talks to one pack at a time, one
  request every 40 ms
  ([daly-can-protocol.md](bms/hardware/daly-can-protocol.md#polling-strategy)).
  The 40 ms gap is sized for the longest reply, `0x95`: up to 16 frames,
  about 8 ms at 250 kbit/s. The controller switches to a pack's transceiver
  just before sending that pack's request. The previous reply is finished by
  then, so no reply is ever cut off. The poller's schedule and its full round
  of about 1.1 s do not change.
- **All three Daly buses run at 250 kbit/s,** so a Daly-to-Daly switch only
  changes the pin routing, not the bit timing. Whether IDF 5.5's TWAI driver
  can reroute the pins without being reinstalled is to be tried. Reinstalling
  it, as the Victron slot does, works either way.
- **Main-bus slot.** Two frames take about 0.5 ms at 500 kbit/s. The slot is
  capped at 5 ms, including both driver reinstalls (to 500 kbit/s and back),
  and fits in the idle part of a 40 ms gap. Run it right before a Daly
  request, so it never lands on a reply. If it did, one reply frame would be
  lost and the next round would read it again, about 1.1 s later.
- **Not measured yet:** how long one driver reinstall takes on the S3. It is
  expected well under 1 ms; check on the bench.
- Each pack still hears a request about every 120 ms, so the packs stay
  awake as they do today.

**Buses not selected.** A Daly only speaks when asked, so nothing is lost on
the buses that are not selected. If one did send unasked, the frame would go
unacknowledged. That Daly would go error passive and stay there, because an
unacknowledged frame never drives a node to bus-off, and it recovers once the
node acknowledges its frames again. On the main bus the BMS node only
transmits, so what it misses while away does not matter.

**What it gives up** against a chip with three controllers, such as the
ESP32-P4: there is no spare controller, and the BMS node cannot listen on
the main bus. Nothing in this design needs either.

Wiring rules, from the S3's experience
([wiring.md](bms/hardware/wiring.md#second-bus-for-the-victron-frames)):

- **Every transceiver's `R` to its own GPIO.** Only the selected one is routed
  into the controller. Never join two `R` outputs: two push-pull drivers on one
  net already killed one transceiver.
- **Every `D` with a 10k pull-up to 3V3**, and held high (recessive) by the
  firmware while that bus is not selected (`hold_recessive()`).
- **Each bus its own twisted pair**, 120 ohm at both ends.

The BMS node therefore needs four CAN transceivers (8 GPIOs) and one UART for
the CM5; see [Node hardware](#node-hardware).

## CM5 links

One serial link per node, point to point. No node relays another's data, so
the three stay independent of each other, and the CM5 cannot disturb the
vehicle bus.

| Node | CM5 UART | CM5 GPIO TX / RX | Overlay |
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
and put 5 V on the node's RX pin.

On the node side the link is a UART of its own, not the console. The ESP-IDF
console stays on USB for bring-up and service.

## Node hardware

**No custom PCB.** Every node is an off-the-shelf ESP32 board plus
ready-made modules, joined by wires. A 5 V supply is available on the winch.

**Board: Espressif ESP32-S3-DevKitC-1-N16R8, the same for all three nodes,**
so one spare fits anywhere. It carries an ESP32-S3-WROOM-1-N16R8, the same
module as the current BMS screen, so the existing BMS port's flash layout,
PSRAM use and Wi-Fi carry over unchanged. Take the WROOM-1 (PCB antenna), not
the WROOM-1U, which needs an external antenna. It has 2.54 mm headers and a
5 V input pin. The cooling nodes leave Wi-Fi off.

The ESP32-P4 was the cooler's chip only because the 4" display board it was
developed on carries one. With the display moved to the CM5, a cooling node
needs one CAN controller (listen-only, never switched), two outputs and a
UART, which the S3 has.

| Part | BMS node | Cooling node | Notes |
|---|---|---|---|
| ESP32-S3-DevKitC-1-N16R8 | 1 | 1 | 5 V in on the 5V pin. |
| CAN transceiver module, 3.3 V | 4 | 1 | SN65HVD230, TJA1051T/3 or TCAN1042V. Not TJA1050: 5 V. |
| ULN2003 driver module | - | 1 | Drives the existing pump and fan relays. |
| RS-422 module, 3.3 V | 0 or 1 | 0 or 1 | Only on a link that needs it, see [CM5 links](#cm5-links). Plus one at the CM5 end. |

### Pin plan

Usable header pins: GPIO1, 2, 4-18, 21, 38-42, 47 and 48. Avoided: GPIO0, 3,
45 and 46 (boot straps), 19-20 (USB), 26-37 (flash and octal PSRAM; 35-37
reach the header but the PSRAM on an R8 module uses them), 43-44 (UART0 to
the USB-UART bridge, the console). The RGB LED is on GPIO48 on board v1.0 and
GPIO38 on v1.1; leave that one free.

The main bus and the CM5 link are on the same pins on every node.

| Signal | BMS node | Cooling node |
|---|---|---|
| Main bus transceiver D / R | GPIO4 / GPIO5 | GPIO4 / GPIO5 |
| Daly #1 transceiver D / R | GPIO6 / GPIO7 | - |
| Daly #2 transceiver D / R | GPIO15 / GPIO16 | - |
| Daly #3 transceiver D / R | GPIO17 / GPIO18 | - |
| CM5 link, UART1 TX / RX | GPIO12 / GPIO13 | GPIO12 / GPIO13 |
| Pump (ULN2003 IN1) | - | GPIO8 |
| Fan (ULN2003 IN2) | - | GPIO9 |
| Spare | GPIO1, 2, 8-11, 14, 21, 39-42, 47, and 38 or 48 | the rest |

Note: the S3-RLCD board running the current BMS firmware uses GPIO2 / GPIO1 for the CM5 link; GPIO12 / GPIO13 is the target for the headless DevKitC.

On the BMS node the controller is routed to one transceiver at a time; the
other three D pins are driven high as GPIOs. **Check every pin against the
board's pin diagram before wiring.**

### Wiring with modules

- **3.3 V modules only.** No ESP32 pin is 5 V tolerant: no TJA1050 CAN modules,
  no MAX490 RS-422 modules. Power the CAN modules from the board's 3V3.
- **Termination resistors.** Most CAN modules come with 120 ohm fitted. Keep
  it on the three Daly modules (each Daly bus is terminated at both ends);
  remove it on the main-bus modules unless that node is at an end of the bus.
- **D pull-ups.** Solder a 10k from D to 3V3 on each Daly module (and the
  BMS node's main-bus module), unless the transceiver's datasheet shows an
  internal pull-up on D, so the bus stays recessive while the board is in
  reset.
- **One wire per R.** Each Daly module's R has its own wire to its own GPIO;
  never join two.
- **Connectors.** No loose Dupont jumpers: crimped housings with latches
  (JST-XH or similar), or soldered, glued and strain-relieved.
- **Ground.** Board, modules, ULN2003 and relay coil supply share one ground.

### Link protocol (proposal)

Newline-delimited JSON, one message per line, both directions, 115200 baud,
one link per node. The full contract is in
[dash/link-protocol.md](dash/link-protocol.md); in short:

- **Node to CM5, unasked, periodic.** The BMS node sends the bank snapshot once
  a second in the format the club website already takes
  ([remote-protocol.md](bms/remote-protocol.md)); the cooling nodes send their
  state four times a second. Each node announces itself with `hello`.
- **CM5 to node: commands**, the console commands (`cfg set`, `out on|off|auto`,
  `status`), carried with an id the reply echoes.
- **Heartbeat** both ways, so each end can show the other as gone.

A line that does not parse is dropped. The periodic data makes a lost line
harmless, and a command whose reply does not come is reported as failed on
the screen, not retried blindly.

## Fail-safe rules

1. **No node waits for the CM5.** Not at boot, not later. A missing CM5
   heartbeat is shown nowhere but on the CM5 itself, and changes no node's
   behaviour.
2. **Every command from the CM5 expires.** Manual overrides already time out
   (`COOLER_DEFAULT_OVERRIDE_MS`, 10 min). Pump and fan share one mode (auto,
   manual ON, manual OFF), stepped by a long press on a gauge. Without a
   signal the node cancels a manual mode, runs both ON in auto, and refuses a
   new manual mode until the signal is back. A future command that changes
   behaviour gets the same treatment.
3. **Settings live on the node.** A setting changed on the dashboard is
   written to the node's NVS by the node; the CM5 holds no setting a node
   needs.
4. **Alarms are shown on the CM5 only.** No node sounds a buzzer or lamp, for
   cooling or for the battery. With the screen off nobody is warned, and that is
   accepted (2026-11-11): the cooling nodes force pump and fan ON on every fault
   they can see, each Daly cuts off its own pack, and the Victron frames carry
   no alarm (`0x35A`) or limits (`0x351`). The screen shows alarms and can
   acknowledge them.
5. **The winch controller's battery data comes from the BMS node only.** With no
   pack online the Victron frames stop and the controller times the battery
   out, as today.
6. **The cooling controllers do not depend on the BMS node,** or on each other.
   L and R do not watch each other either: each side looks after itself.
7. **A dead cooling node means cooling ON.** The firmware already forces pump and
   fan ON for every fault it can see (stale or missing temperature, bus-off,
   bad config). This rule covers the ones it cannot: no power, held in reset,
   a boot loop, a hang until the task watchdog reboots it. See
   [Dead node, cooling on](#dead-node-cooling-on).

### Dead node, cooling on

Pump and fan are already switched by relays on the winch. The node drives each
relay coil through a ULN2003 channel (low side), and the pump or fan is wired
through the relay's **normally closed** contact. A node's output pin is undriven
whenever the firmware is not running it - unpowered, in reset, through ROM
boot - and a ULN2003 input left floating is off. So undriven means coil off,
contact closed, pump or fan running:

| Node state | Pin | ULN2003 | Relay coil | Pump / fan |
|---|---|---|---|---|
| Running, cooling OFF | high | on | energised | off |
| Running, cooling ON | low | off | off | on |
| Unpowered, reset, ROM boot, boot loop | floating | off | off | on |
| Hung | - | - | - | task watchdog reboots it within 5 s, then as the row above |

- The firmware needs no change: set `COOLER_PUMP_ACTIVE_LOW` and
  `COOLER_FAN_ACTIVE_LOW` (pin low = on). The output is driven OFF first thing
  at boot, as today.
- **Pump and fan pins.** The rule holds only if the pin stays undriven and
  unpulled until the firmware takes it. GPIO8 and GPIO9 are not boot straps
  and not on the USB or console UART, which toggle during boot; confirm with
  a meter on the bench that they float through power-up, reset and ROM boot.
- **No pull-down needed.** The ULN2003's own input resistors keep a floating
  input off. A relay or MOSFET module put in its place must do the same; not
  a "low-level trigger" opto relay module on 5 V, which a 3.3 V high does not
  switch off cleanly, and not an IRF520 module, which 3.3 V does not switch on.
- **ULN2003 wiring.** Each output to the low side of a relay coil, the coil's
  high side to the coil supply, the module's COM to the coil supply too (its
  built-in flyback diodes need that), GND to the node's ground.
- **To check on the existing relays** (open point): they must have a normally
  closed contact (terminal 87a on a 5-pin automotive relay; a 4-pin relay has
  none and has to be swapped); their coil must be switched on the ground side,
  or the wiring changes; and the coil must be rated for continuous duty, see
  the cost below.
- **Supplies.** The relay coil may share the node's supply: losing it closes the
  contact and the load runs, the safe side. The *load's* supply must not: put
  pump and fan behind their own fuse, or a blown node fuse stops them too.
- **Cost:** pump and fan run for the second or so between power-up and the
  firmware taking the pins, then the boot grace holds them off until the first
  Sevcon frame. A relay coil is energised whenever the side is cool, which is
  most of the time; check the coil current against the supply.
- What this does not cover: firmware that runs, feeds the watchdog and still
  drives the wrong level. That is what the core's tests are for.

## What changes in the code

| Where | Change |
|---|---|
| `apps/cooler` | New headless `port/esp32s3` (no panel, backlight or LVGL), built from the P4 port's CAN code (`can_source.c`, on the shared `twai_link` in `lib/esp32/lier_esp`, which already runs on the S3); side setting in NVS; serial link to the CM5; default bitrate 500 kbit/s; outputs active low by default (dead node = cooling on). `port/esp32p4` (the old 4" display board) is parked: not in the plans, not built or checked any more. |
| `apps/bms` | Headless board variant of the existing `port/esp32` (no panel) for the S3-DevKitC-1: the one controller switched over four transceivers (main bus at 500 kbit/s in the once-a-second Victron slot, the three Dalys at 250 kbit/s in turn), serial link to the CM5. Wi-Fi, web UI and club website reporting stay as they are. `core/` should not need to change. |
| new CM5 port | LVGL on Linux (DRM/KMS, evdev touch) reusing `apps/bms/ui` and `apps/cooler/ui`; reads the three serial links. No reporting of its own. |

## Open points

- **Pin plan.** Taken from Espressif's DevKitC-1 pin layout; check it against
  the board's pin diagram, and on the bench, before wiring the winch.
- **Four-way switching on the bench.** Time a driver reinstall on the S3, and
  run the Daly polling and the Victron slot together on four transceivers
  before trusting the timing in [Daly buses](#daly-buses-250-kbits-one-per-pack).
- **Existing pump and fan relays.** Normally closed contact (87a), coil
  switched on the ground side, rated for continuous duty. See
  [Dead node, cooling on](#dead-node-cooling-on).
- **Firmware updates once installed.** The BMS node can update over Wi-Fi.
  The cooling nodes only have USB, unless updates go through the CM5 over the
  serial link.
- **Victron receiver.** The design assumes Controller Sonke is the controller
  that reads `0x355`/`0x356` and that it is on the main bus at 500 kbit/s.
  Confirm, and confirm nothing else uses those IDs.
- **Sevcon data on the dashboard.** The CM5 sees the vehicle only through the
  nodes. Anything beyond motor temperature (speed, current) means a cooling node
  decodes and forwards it.
- **BMS node power from the battery.** It has to keep running with the winch
  off, so it is fed from the battery bank, not the switched winch supply.
  Open: the converter from bank voltage to 5 V, the standby draw (S3 with
  Wi-Fi, and transceivers) against the bank's capacity over a week or two parked, and
  that polling keeps the Dalys awake
  ([daly-can-protocol.md](bms/hardware/daly-can-protocol.md#sleep-and-wake-up)).
  A slower poll and report rate while the winch is off may be needed.
- **Link protocol details.** Message fields, rates and baud rate are a
  proposal until the first port implements them.
