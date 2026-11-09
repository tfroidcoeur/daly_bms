# Daly smart BMS - CAN protocol

## Status of this document

Two sources sit behind this page, and they do not entirely agree.

1. **Daly's own "Daly CAN Communications Protocol V1.0"** (Dongguan Daly
   Electronics, initial version 2019-06-11). Field-level, authoritative, and the
   basis of every table below.
2. **Community reverse-engineering** - dbus-serialbattery, the DIY Solar Power
   Forum threads - which is what this project was originally built from.

They match byte for byte on `0x90`, `0x91`, `0x92`, `0x93` and `0x97`, including
both biased fields (current at 30000 offset, temperature at 40 offset) and the
identifier layout. Two places differ, and both are called out in the tables:

| | Daly V1.0 | Community layout | What the code does |
|---|---|---|---|
| `0x95` / `0x96` byte 0 | frame number **from 0** | frame index **from 1** | learns which, per pack |
| `0x94` bytes 5-7 | **reserved** | cycle count in 5-6 | reads it, flags whether it was there |

Neither disagreement is a rounding error. Pick the wrong frame base and the
decisive frame of every burst is discarded, so the set never completes and
**no cell data is ever published at all**. `apps/bms/core/daly_proto.c` therefore does
not choose: it works the base out from the traffic. See [the frame numbering
section](#frame-numbering-0-based-or-1-based) below.

### Which one real firmware follows

On both disputed rows, **the community layout** - confirmed for the frame
numbering on this project's own pack (see the next section). Daly never
revised them: the UART/485 document V1.2 (2020-12-22, which revises V1.0 and
shares the same `0x90`-`0x98` payloads) still says 0-based and reserved. Every
driver written against real hardware disagrees with the document:

| Driver | Frame byte 0 | `0x94` bytes 5-6 |
|---|---|---|
| dbus-serialbattery, serial and **CAN** | 1-based - "daly is 1 based" | cycle count |
| matthewgream/DalyBMSInterface (2024) | 1-based - rejects a first frame that is not 1 | cycle count |
| maland16/daly-bms-uart | ignores it | cycle count |

So expect `01` and a cycle count. The decoder copes with either, which costs a
1-based pack one polling round at startup and nothing else.

A third row is disputed and neither document settles it:
**the direction of the current.** See `0x90` below.

Newer Daly hardware also speaks a Modbus protocol (start byte `0xD2`) on its
RS485 port. That does not touch CAN; dbus-serialbattery's CAN driver still uses
the `0x18xx0140` identifiers below.

**The `0x98` fault bits are fully specified** (Daly V1.0), and the display names
them - see the note under that command.

Everything here still wants checking against real hardware. The raw frame logger
(`CONFIG_BMS_RAW_LOGGER`, and `--raw` on the host simulator) exists for that, and
[bring-up-usb-can.md](../../common/hardware/bring-up-usb-can.md) says what to compare against what.

### Observed on real hardware

First contact, 2026-09-27: one new pack, 24S, factory address `0x01`, over an
IXXAT USB-to-CAN V2 at 250 kbit/s. It was charging at about 12 A at 100 % SoC.
249 requests, 224 replies, no bus errors.

| Question | Answer on this pack |
|---|---|
| Frame numbering, `0x95` and `0x96` | **1-based** - bursts run `01`..`08`, and `0x96`'s single frame is `01` |
| Sum of the 24 cells vs `0x90` | 81.156 V vs 81.10 V - agrees at `0x90`'s 0.1 V resolution |
| `0x91` extremes vs the cell array | max 3403 mV #4, min 3371 mV #13 - exactly where the decoder put them |
| Current direction | `0x93` says charging and the current decodes positive: the default `DALY_CURRENT_SIGN` agrees. Load test still to do |
| `0x94` bytes 5-7 | `00 00 41`. The app shows **0 cycles** on these new packs, which fits a cycle count of 0 in bytes 5-6 but cannot yet tell it from reserved bytes; the first real cycle settles it. Byte 7 = `0x41` is unexplained and not the cycle count |
| `0x94` charger status | reads 0 while `0x93` says charging - this model may not detect its charger |
| `0x97` balancing | **open**. A single bit, byte 1 bit 2, held steady for a minute. That is cell 11 read LSB-first (as here and in maland16) or cell 14 read MSB-first - and neither is a high cell: they rank about 16th and 10th of 24, while 4, 8 and 19 were highest throughout. Daly's app shows which cell it balances; that is the check |
| `0x98` | all zero - nothing to test the names against yet |

## Physical layer

| | |
|---|---|
| Bit rate | **250 kbit/s** (Daly V1.0 §1.1). Not configurable on stock firmware: no app or PC setting changes it (manual section 5.1 gives 250 kb/s; the Smart BMS app's CAN setup offers only inverter protocols, no bitrate). Daly confirmed by direct contact that 500 kbit/s requires a modified firmware, offered at about 150 EUR per BMS. The "inverter protocol" mode set in BMS Monitor/PCMaster can run the port at 500k for a Victron GX, but then it sends Pylontech/Victron frames instead of answering `0x90`-`0x98`, so it is no use here |
| Frame format | **29-bit extended** identifiers |
| Data length | 8 bytes, always |

(A few customised Daly units use standard 11-bit frames instead. If nothing
answers on extended IDs, that is the first thing to check.)

## Identifier layout

The BMS address is a *field inside the identifier*, which is how several BMS units
share one bus. Daly V1.0 §2.3 writes it as "Priority + Data ID + BMS Address + PC
Address", with the two addresses swapped in the reply:

```
Request  (host -> BMS):   0x18 | cmd | bms_addr | host_addr
Response (BMS -> host):   0x18 | cmd | host_addr | bms_addr
                          ^^^^   ^^^   ^^^^^^^^   ^^^^^^^^^
                          prio   cmd   dest       source
```

- `0x18` is the priority nibble pair, constant.
- `host_addr` is **`0x40`**, which Daly call the "upper computer".
- `bms_addr` defaults to **`0x01`**, the "BMS master".

The document's own worked examples are `0x18100140` outbound and `0x18104001`
inbound, i.e. data ID `0x10` in place of a real command.

Other addresses Daly reserve, worth knowing so they are not mistaken for a pack:
Bluetooth app `0x80`, GPRS `0x20`.

Worked example, asking BMS #1 for SoC / voltage / current:

```
  request  ID 0x18900140    (cmd 0x90, to BMS 0x01, from host 0x40)
  response ID 0x18904001    (cmd 0x90, to host 0x40, from BMS 0x01)
```

Every request carries **8 bytes of zero** - Daly's table gives the send direction
of every command as "Byte0~Byte7: Reserved".

### Three BMS units on one bus

Each unit must have a distinct address, set with Daly's Windows **BmsMonitor**
tool. The *Smart BMS* phone app does not set the board number reliably.

| Unit | Address | Request ID for cmd 0x90 | Response ID |
|---|---|---|---|
| Pack 1 | `0x01` | `0x18900140` | `0x18904001` |
| Pack 2 | `0x02` | `0x18900240` | `0x18904002` |
| Pack 3 | `0x03` | `0x18900340` | `0x18904003` |

Leave `0x04`, `0x05` free for future packs. Two units sharing an address will
collide continuously and neither will be readable.

## Command table

All payloads are 8 bytes, big-endian.

### `0x90` - pack voltage, current, SoC

| Bytes | Field |
|---|---|
| 0-1 | Cumulative total voltage, u16, **0.1 V** |
| 2-3 | Gather total voltage, u16, 0.1 V (often unused) |
| 4-5 | Current, u16, **0.1 A, offset 30000** -> `A = (raw - 30000) / 10` |
| 6-7 | SoC, u16, **0.1 %** |

**Sign convention: disputed.** Daly's document gives the offset and the scale
but not the direction, and the drivers in circulation disagree.
dbus-serialbattery - the most widely deployed - computes `(raw - 30000) / -10`,
so above the bias is *discharge*, and ships an `INVERT_CURRENT_MEASUREMENT`
switch besides. maland16's daly-bms-uart reads above the bias as charge, which
is this project's default.

So it is a setting, `DALY_CURRENT_SIGN` in `apps/bms/core/daly_proto.h`, settled at
bring-up: under load the current must read negative. If it reads positive,
enable `CONFIG_BMS_INVERT_CURRENT` on the device (or build the host with
`-DBMS_INVERT_CURRENT=ON`). Whatever the wire does, the model's convention is
fixed - positive `pack_ma` is charging.

Nothing safety-relevant depends on getting this right. The overview dial shows
magnitude, its CHARGING badge comes from `0x93`'s state byte, and so does the
charging-below-freezing alarm. Only the pack page's signed amps and watts do.

### `0x91` - cell voltage extremes

| Bytes | Field |
|---|---|
| 0-1 | Max cell voltage, u16, mV |
| 2 | Cell number of the max (1-based) |
| 3-4 | Min cell voltage, u16, mV |
| 5 | Cell number of the min (1-based) |
| 6-7 | unused |

### `0x92` - temperature extremes

| Bytes | Field |
|---|---|
| 0 | Max temperature, u8, **offset 40** -> `degC = raw - 40` |
| 1 | Sensor number of the max |
| 2 | Min temperature, u8, offset 40 |
| 3 | Sensor number of the min |
| 4-7 | unused |

### `0x93` - MOSFET state and remaining capacity

| Bytes | Field |
|---|---|
| 0 | State: 0 = stationary, 1 = charging, 2 = discharging |
| 1 | Charge MOSFET on/off |
| 2 | Discharge MOSFET on/off |
| 3 | BMS life, 0-255, increments each frame - useful as a liveness check |
| 4-7 | Remaining capacity, u32, mAh |

### `0x94` - configuration and status

| Bytes | Field |
|---|---|
| 0 | Number of cells ("No of battery string") |
| 1 | Number of temperature sensors |
| 2 | Charger status: 0 = disconnected, 1 = connected |
| 3 | Load status: 0 = disconnected, 1 = connected |
| 4 | DI/DO bits: 0-3 = DI1-DI4, 4-7 = DO1-DO4 |
| 5-7 | **Reserved per Daly V1.0**; cycle count in 5-6 per the community layout |

Poll this once at startup: it tells you how many cells and sensors to expect, and
therefore how many `0x95` / `0x96` frames will arrive.

Bytes 5-6 are the disputed field. `apps/bms/core/daly_proto.c` reads them as a u16 cycle
count but sets `cycles_valid` only if there was something there, so a pack that
really does reserve them shows no cycle count rather than a plausible zero.
**The pack detail page is the readout for this**: a `CAPACITY` field reading
`240.0 Ah 133 cy` means the firmware fills those bytes, and one reading
`240.0 Ah` alone means it follows the document.

### `0x95` - individual cell voltages (multi-frame)

One request produces `ceil(cell_count / 3)` response frames - up to 16 frames for
48 cells, which is where Daly's "maximum 96 byte, sent in 16 frames" comes from.

| Bytes | Field |
|---|---|
| 0 | Frame number - see below. `0xFF` means the frame is invalid |
| 1-2 | Cell voltage, u16, mV |
| 3-4 | Cell voltage, u16, mV |
| 5-6 | Cell voltage, u16, mV |
| 7 | Reserved |

Cell index = `position_in_burst * 3 + slot`. Trailing slots in the last frame are
padding - ignore anything past `cell_count`.

The parser must tolerate out-of-order and dropped frames: track which positions
have arrived and only commit a complete set.

### `0x96` - individual cell temperatures (multi-frame)

`ceil(temp_count / 7)` frames - Daly's "maximum 21 byte, send in 3 frames" for 16
sensors.

| Bytes | Field |
|---|---|
| 0 | Frame number - see below |
| 1-7 | 7 temperatures, u8 each, offset 40 |

### Frame numbering: 0-based or 1-based?

Daly V1.0 is unambiguous about its own intent:

> `0x95` - Byte0: frame number, starting from 0, 0xFF invalid
> `0x96` - Byte0: frame number, starting at 0

The community layout this project was built from says the index is 1-based, and
firmware in service is widely reported to behave that way. Nothing inside a frame
says which you are talking to, and getting it wrong publishes nothing at all
rather than publishing something wrong.

So `apps/bms/core/daly_proto.c` learns it, per pack and per command, from the only two
observations that can come from one scheme and not the other:

| Observation | Conclusion |
|---|---|
| byte 0 == 0 | 0-based; a 1-based burst never sends this |
| byte 0 == frame count | 1-based; a 0-based burst stops one short of its own count |

Anything in between is consistent with both and is discarded while the question
is open, because a frame that cannot be placed must not be stored. A 0-based pack
settles it on the first frame of its first burst and loses nothing. A 1-based pack
settles it on the last frame, so its cells appear one polling round later - about
a second, once, at startup.

`tools/daly_sim.py --frame-base 0` makes the simulator speak the documented
scheme; the default is 1. Both are covered by the `0x95/0x96 frame numbering`
unit test.

### `0x97` - cell balancing state

Bit 0 = cell 1 balancing, through to bit 47 = cell 48. Bits 48-63 reserved.
0 = closed, 1 = open.

**The bit order is not settled.** This project and maland16 read it LSB-first,
byte by byte (cell = byte × 8 + bit + 1); dbus-serialbattery reads a big-endian
word from bit 48 down, which puts cell 1 in byte 1 and is reported not to work
(its issue #752). On real hardware one bit - byte 1, bit 2 - pointed at neither
of the high cells under either reading; see
[Observed on real hardware](#observed-on-real-hardware). Only the balancing
marker on the cells page depends on this.

### `0x98` - failure / alarm flags

Fully specified by Daly V1.0. Every bit is 0 = no error, 1 = error.

| Byte | Bit 0 | Bit 1 | Bit 2 | Bit 3 | Bit 4 | Bit 5 | Bit 6 | Bit 7 |
|---|---|---|---|---|---|---|---|---|
| 0 | cell volt high L1 | cell volt high L2 | cell volt low L1 | cell volt low L2 | sum volt high L1 | sum volt high L2 | sum volt low L1 | sum volt low L2 |
| 1 | chg temp high L1 | chg temp high L2 | chg temp low L1 | chg temp low L2 | dischg temp high L1 | dischg temp high L2 | dischg temp low L1 | dischg temp low L2 |
| 2 | chg overcurrent L1 | chg overcurrent L2 | dischg overcurrent L1 | dischg overcurrent L2 | SOC high L1 | SOC high L2 | SOC low L1 | SOC low L2 |
| 3 | diff volt L1 | diff volt L2 | diff temp L1 | diff temp L2 | reserved | reserved | reserved | reserved |
| 4 | chg MOS temp high | dischg MOS temp high | chg MOS temp sensor err | dischg MOS temp sensor err | chg MOS adhesion err | dischg MOS adhesion err | chg MOS open circuit err | dischg MOS open circuit err |
| 5 | AFE collect chip err | voltage collect dropped | cell temp sensor err | EEPROM err | RTC err | precharge failure | communication failure | internal communication failure |
| 6 | current module fault | sum voltage detect fault | short circuit protect fault | low volt forbidden chg fault | reserved | reserved | reserved | reserved |
| 7 | fault code (not a bitfield) | | | | | | | |

"L1" and "L2" are Daly's two alarm levels: L1 is a warning, L2 the protection
trip.

dbus-serialbattery groups the bytes the same way and agrees bit for bit where
it decodes them (byte 1 in full), which is the independent check on the table.

`apps/bms/core/daly_proto.c` names every bit in plain language (`daly_fault_name()`),
leaves the reserved ones unnamed, and picks the one worth a line: the first
level-2 or hardware fault, else the first level-1 flag. A level-1 flag shows as
a warning, anything else as an alarm - including a reserved bit that turns up
set. The overview and the pack page show that one by name with the others
counted; `sim_headless` names them all and keeps the raw bytes beside them.

## Polling strategy

A full round for one pack is `0x90`, `0x91`, `0x92`, `0x93`, `0x95`, and less often
`0x94`, `0x96`, `0x97`, `0x98`.

Poll one pack at a time, round-robin across the three, spacing requests so replies
(especially the multi-frame `0x95`) do not overlap between packs. At 250 kbit/s a
full round for three packs comfortably fits in about a second, which matches the
display's refresh budget anyway.

A pack that misses several consecutive rounds is marked offline and drawn as
`NO DATA` rather than showing stale values.

## Sleep and wake-up

The packs use Daly's blue Smart Active Balance BMS (sold as "Balance BMS
4S-24S 40A-500A"). The protocol documents say nothing about power states.
What follows comes from that BMS's manual (see [daly/](daly/README.md)) and
from Daly's article
[DALY Smart BMS Control Strategy](https://www.dalybms.com/news/daly-smart-bms-control-strategy/),
which covers the smart BMS range in general:

- **Going to sleep:** after **3600 s** (default) with no communication, no
  charge or discharge current and no wake-up signal, the BMS enters low-power
  mode. The manual rates it at **≤ 1.25 W working and ≤ 0.025 W asleep**.
- **Waking up:** it returns to working state as soon as it "detects
  communication signals or charge/discharge currents". The article lists
  **CAN communication activation wake-up** and 485 communication activation
  wake-up among the ways to power it on. A discharge of at least 2 A, or a
  charger at least 2 V above pack voltage, also wakes it.
- **MOSFETs while asleep:** they stay closed, so the pack keeps supplying
  power, unless undervoltage is detected, in which case they open.
- **Activation:** plugging in the sampling cable activates it. Bluetooth is
  built in. The manual names one button input, the UART port's pin 4, `S1`
  ("Activate button"). It also has a `KEY` port for a key switch (`KEY+` pin
  1, `KEY-` pin 4) without saying what the switch does. It does not mention
  CAN wake-up; only the article does.

What this means for this project: the poller sends a request every 40 ms and
never stops, including to packs it has marked offline, so each pack hears from
the bus about every 120 ms. The 3600 s idle timer therefore keeps resetting and
**the packs stay awake while the display is powered**. By the manual's ratings
that costs up to about 1.2 W more per pack than sleeping, up to ~3.7 W for
the three, or ~90 Wh a day. Those are maximums; the real draw is not measured. A pack that fell asleep while the display was off
should be woken by the first request. Not yet confirmed on this project's own
packs: let one sleep, then watch with `candump` whether it answers.

The sleep timeout is a setting ("Sleep Waiting Time" in the app,
PowerDownDelay in Daly's PC software). Forum reports disagree on whether
raising it to 65535 actually stops the BMS from sleeping:
<https://diysolarforum.com/threads/disable-sleep-mode-on-daly-bms-via-uart-and-sinowealth.17057/>,
<https://diysolarforum.com/threads/daly-bms-going-on-sleep-mode-how-to-wake-up.24794/>.

## Sources

### Daly documents

The protocol PDFs and Daly's manuals are kept in [`daly/`](daly/README.md),
downloaded by [`daly/fetch-daly-docs.sh`](daly/fetch-daly-docs.sh).

- **Daly CAN Communications Protocol V1.0**, Dongguan Daly Electronics Co., Ltd,
  2019-06-11. Mirrored at
  <https://robu-prod-media.s3.ap-south-1.amazonaws.com/uploads/2022/02/Daly-CAN-Communications-Protocol-V1.0-1.pdf>
- <https://www.dalybms.com/news/daly-three-communication-protocols-explanation/>
- **Daly UART/485 Communications Protocol V1.2**, 2020-12-22 - same payloads,
  same two rows unrevised:
  <https://robu.in/wp-content/uploads/2021/10/Daly-UART_485-Communications-Protocol-V1.21-1.pdf>
- **DALY Smart BMS Control Strategy** - sleep mode, wake-up conditions, MOSFET
  behaviour: <https://www.dalybms.com/news/daly-smart-bms-control-strategy/>
- **Smart Active Balance BMS User Manual**, the manual for these packs - sleep
  timer, power ratings, port pinouts (UART pin 4 `S1` is the activate button):
  <https://www.dalyelec.com/software_jhbe.html>
- **DALY Smart BMS User Guide** (app guide, hosted by a reseller) - Bluetooth
  turns off after about an hour idle:
  <https://www.bigweibattery.com.au/wp-content/uploads/2023/09/DALY-BMS-User-Manual.pdf>
- Daly manuals for many models, collected by a third party:
  <https://manuals.plus/category/daly-bms>

### Community

- dbus-serialbattery's Daly drivers, serial and CAN:
  <https://github.com/Louisvdw/dbus-serialbattery/tree/master/etc/dbus-serialbattery/bms>
- <https://github.com/matthewgream/DalyBMSInterface>
- <https://github.com/maland16/daly-bms-uart>
- <https://github.com/Louisvdw/dbus-serialbattery/discussions/561>
- <https://diysolarforum.com/threads/decoding-the-daly-smartbms-protocol.21898/page-2>
- <https://diysolarforum.com/threads/daly-bms-can-and-arduino.22268/>
