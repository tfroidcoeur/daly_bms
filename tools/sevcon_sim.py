#!/usr/bin/env python3
"""
Fake one or two Sevcon Gen4 motor controllers on a CAN interface, using python-can.

Setup:
    python3 -m venv .venv && .venv/bin/pip install -r tools/requirements.txt
    sudo modprobe vcan
    sudo ip link add dev vcan0 type vcan
    sudo ip link set up vcan0

Run:
    .venv/bin/python tools/sevcon_sim.py --node both --scenario warmup

Watch raw traffic with `candump vcan0`.

Because this goes through python-can, the same simulator drives a real adapter as
well as vcan:

    .venv/bin/python tools/sevcon_sim.py -I slcan -i /dev/ttyACM0 -b 250000

Each node sends, every period (--rate-ms):
    SYNC        COB-ID 0x80 (node 1) or 0x90 (node 2), DLC 0
    TPDO2       COB-ID 0x280+N (or --cob-id), DLC 8: motor temperature int16 LE
                in bytes 0-1, heatsink temperature int8 in byte 2, rest zero
    heartbeat   COB-ID 0x700+N, DLC 1, 0x05 (operational), once a second: sent
                on every round(1000 / rate-ms)-th tick, on the ticks where the
                node is not silent

Scenarios (--scenario), all in motor temperature degC:
    warmup       20 -> 95 over 60 s, 95 -> 30 over 60 s, then hold 30
    steady       constant --temp (default 45)
    hover        sawtooth of +/-3 around --temp (default 50), period 20 s
    dropout      steady at --temp, but silent (no frames at all) for 20-35 s
    sensor-open  constant 250, heatsink reads 30
    sensor-short constant -50, heatsink reads 30
    noisy        --temp plus a random integer in [-1, +1] each period, seeded
                 with --seed so runs are reproducible

With --node both, node 2 runs the same scenario 10 degC cooler than node 1.
Scenario time is nominal (tick * rate-ms), never the wall clock, so a given seed
and tick always produce the same frames.
"""

import argparse
import random
import struct
import sys
import time

try:
    import can
except ImportError:
    sys.exit("python-can is not installed.\n"
             "  python3 -m venv .venv && "
             ".venv/bin/pip install -r tools/requirements.txt")

SYNC_COB_ID = {1: 0x80, 2: 0x90}
TPDO2_COB_BASE = 0x280
HEARTBEAT_COB_BASE = 0x700
HEARTBEAT_OPERATIONAL = 0x05

MOTOR_MIN, MOTOR_MAX = -50, 250     # sensor range, degC
HEATSINK_FAULT_C = 30               # heatsink reading while the motor sensor is faulty
NODE2_OFFSET_C = -10
SENSOR_FAULTS = ("sensor-open", "sensor-short")


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


def sync_cob_id(node):
    return SYNC_COB_ID[node]


def tpdo2_cob_id(node, override=None):
    return TPDO2_COB_BASE + node if override is None else override


def heartbeat_cob_id(node):
    return HEARTBEAT_COB_BASE + node


def heartbeat_every_ticks(rate_ms):
    """Ticks between heartbeats: once a second, or as near as the period allows."""
    return max(1, round(1000 / rate_ms))


def encode_tpdo2(motor_c, heatsink_c):
    """TPDO2 payload: motor int16 LE in 0-1, heatsink int8 in 2, zero after."""
    return struct.pack("<hb", motor_c, heatsink_c) + bytes(5)


def heatsink_for(motor_c, sensor_fault):
    if sensor_fault:
        return HEATSINK_FAULT_C
    return clamp(motor_c - 15, -128, 127)


def node_frames(node, motor_c, sensor_fault=False, cob_id=None, heartbeat=False):
    """The (COB-ID, data) frames one node sends in one period, in wire order."""
    motor_c = clamp(motor_c, MOTOR_MIN, MOTOR_MAX)
    frames = [
        (sync_cob_id(node), b""),
        (tpdo2_cob_id(node, cob_id),
         encode_tpdo2(motor_c, heatsink_for(motor_c, sensor_fault))),
    ]
    if heartbeat:
        frames.append((heartbeat_cob_id(node), bytes([HEARTBEAT_OPERATIONAL])))
    return frames


def tick_frames(tick, nodes, scenario, temp_at, rate_ms, cob_id=None):
    """Every (COB-ID, data) frame for one period, in send order. Pure.

    temp_at is the scenario's temp_at(t); scenario is its name, which decides
    whether the heatsink reads as a sensor fault.
    """
    t = tick * rate_ms / 1000.0
    motor = temp_at(t)
    if motor is None:
        return []
    sensor_fault = scenario in SENSOR_FAULTS
    beat = tick % heartbeat_every_ticks(rate_ms) == 0
    frames = []
    for n in nodes:
        m = motor + NODE2_OFFSET_C if n == 2 else motor
        frames += node_frames(n, m, sensor_fault, cob_id=cob_id, heartbeat=beat)
    return frames


# -- scenarios: pure functions of nominal time -------------------------------

def _warmup(t):
    if t < 60:
        return round(20 + 75 * t / 60)
    if t < 120:
        return round(95 + (30 - 95) * (t - 60) / 60)
    return 30


def _steady(temp):
    return lambda t: temp


def _hover(temp):
    def temp_at(t):
        phase = (t % 20.0) / 20.0
        return round(temp - 3 + 6 * phase)
    return temp_at


def _dropout(temp):
    def temp_at(t):
        return None if 20 <= t < 35 else temp
    return temp_at


def _noisy(temp, seed):
    def temp_at(t):
        # Keyed on seed and nominal time in ms, so the sequence is fixed for a seed.
        noise = random.Random(seed * 1_000_003 + round(t * 1000)).randint(-1, 1)
        return temp + noise
    return temp_at


SCENARIOS = ("warmup", "steady", "hover", "dropout", "sensor-open", "sensor-short",
             "noisy")


def make_scenario(name, temp=45, seed=1):
    """Return temp_at(t_seconds) -> int degC, or None to send nothing this period."""
    if name == "warmup":
        return _warmup
    if name == "steady":
        return _steady(temp)
    if name == "hover":
        return _hover(temp)
    if name == "dropout":
        return _dropout(temp)
    if name == "sensor-open":
        return _steady(250)
    if name == "sensor-short":
        return _steady(-50)
    if name == "noisy":
        return _noisy(temp, seed)
    raise ValueError(f"unknown scenario: {name}")


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-i", "--channel", default="vcan0",
                    help="CAN channel (default vcan0)")
    ap.add_argument("-I", "--interface", default="socketcan",
                    help="python-can bus type (default socketcan)")
    ap.add_argument("-b", "--bitrate", type=int, default=250000,
                    help="bit rate; ignored by vcan (default 250000)")
    ap.add_argument("--node", choices=("1", "2", "both"), default="1",
                    help="which controller to simulate (default 1)")
    ap.add_argument("-s", "--scenario", choices=SCENARIOS, default="warmup")
    ap.add_argument("--temp", type=int, default=None, metavar="C",
                    help="temperature for steady, hover, dropout and noisy "
                         "(default 45, or 50 for hover)")
    ap.add_argument("--seed", type=int, default=1,
                    help="noisy scenario: random seed (default 1)")
    ap.add_argument("--rate-ms", type=int, default=250, metavar="MS",
                    help="period between SYNC frames (default 250)")
    ap.add_argument("--cob-id", type=lambda s: int(s, 0), default=None, metavar="ID",
                    help="TPDO2 COB-ID, hex accepted, e.g. 0x2A1 "
                         "(default 0x280+N; single node only)")
    args = ap.parse_args()

    if args.rate_ms <= 0:
        ap.error("--rate-ms must be positive")
    if args.cob_id is not None:
        if args.node == "both":
            ap.error("--cob-id needs a single node, not --node both")
        if not 0 < args.cob_id <= 0x7FF:
            ap.error("--cob-id must be an 11-bit COB-ID")

    temp = args.temp
    if temp is None:
        temp = 50 if args.scenario == "hover" else 45

    nodes = (1, 2) if args.node == "both" else (int(args.node),)
    temp_at = make_scenario(args.scenario, temp, args.seed)

    try:
        bus = can.Bus(interface=args.interface, channel=args.channel,
                      bitrate=args.bitrate)
    except Exception as e:
        sys.exit(f"cannot open {args.interface}:{args.channel}: {e}\n"
                 f"  sudo modprobe vcan && "
                 f"sudo ip link add dev {args.channel} type vcan && "
                 f"sudo ip link set up {args.channel}")

    print(f"sevcon_sim: node(s) {', '.join(map(str, nodes))} on "
          f"{args.interface}:{args.channel}, scenario '{args.scenario}', "
          f"period {args.rate_ms} ms")

    period = args.rate_ms / 1000.0
    next_tick = time.monotonic()
    tick = 0

    with bus:
        while True:
            for cob, data in tick_frames(tick, nodes, args.scenario, temp_at,
                                         args.rate_ms, args.cob_id):
                bus.send(can.Message(arbitration_id=cob, data=data,
                                     is_extended_id=False))

            tick += 1
            next_tick += period
            time.sleep(max(0.0, next_tick - time.monotonic()))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print()
