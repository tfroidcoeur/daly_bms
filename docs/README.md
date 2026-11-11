# Documentation

How the boards fit together on the winch, and why: [architecture.md](architecture.md).

This repository holds two apps. Each has its own folder here. Notes that apply
to both are in `common/`.

**BMS display** (`apps/bms/`): a Waveshare ESP32-S3-RLCD-4.2 reflective screen
showing the Daly BMS packs on a CAN bus: state of charge, current and per-cell
health. Its docs are in [bms/](bms/).

**Cooler**: a Waveshare ESP32-P4 round touch display showing the
motor temperature, and switching the pump and fan. Its docs are in
[cooler/](cooler/).

## bms/

- [bring-up-remote.md](bms/bring-up-remote.md)
- [core-design.md](bms/core-design.md)
- [fonts.md](bms/fonts.md)
- [porting.md](bms/porting.md)
- [remote-protocol.md](bms/remote-protocol.md)

## bms/hardware/

- [README.md](bms/hardware/README.md)
- [bring-up-board.md](bms/hardware/bring-up-board.md)
- [daly-can-protocol.md](bms/hardware/daly-can-protocol.md)
- [esp32-s3-rlcd-4.2.md](bms/hardware/esp32-s3-rlcd-4.2.md)
- [wiring.md](bms/hardware/wiring.md)
- [daly/README.md](bms/hardware/daly/README.md)

## common/

- [hardware/bring-up-usb-can.md](common/hardware/bring-up-usb-can.md)
- [hardware/sn65hvd230.md](common/hardware/sn65hvd230.md)

## cooler/

- [hardware/esp32-p4-lcd-4c.md](cooler/hardware/esp32-p4-lcd-4c.md)
