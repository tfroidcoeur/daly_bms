"""Tests for the Sevcon simulator's frame encoding and scenarios. No CAN bus needed."""

import struct

import pytest

import sevcon_sim as sim


def test_encode_tpdo2_basic():
    assert sim.encode_tpdo2(63, 48) == bytes([63, 0, 48, 0, 0, 0, 0, 0])


def test_encode_tpdo2_negative_motor():
    assert sim.encode_tpdo2(-50, 30)[0:2] == bytes([0xCE, 0xFF])


def test_encode_tpdo2_max_motor():
    assert sim.encode_tpdo2(250, 0)[0:2] == bytes([0xFA, 0x00])


def test_encode_tpdo2_negative_heatsink_twos_complement():
    payload = sim.encode_tpdo2(50, -20)
    assert payload[2] == 0xEC
    assert struct.unpack("<b", payload[2:3])[0] == -20


def test_encode_tpdo2_is_eight_bytes_with_zero_tail():
    payload = sim.encode_tpdo2(-50, -50)
    assert len(payload) == 8
    assert payload[3:] == bytes(5)


def test_default_cob_ids():
    assert sim.sync_cob_id(1) == 0x80
    assert sim.sync_cob_id(2) == 0x90
    assert sim.tpdo2_cob_id(1) == 0x281
    assert sim.tpdo2_cob_id(2) == 0x282
    assert sim.heartbeat_cob_id(1) == 0x701
    assert sim.heartbeat_cob_id(2) == 0x702


def test_tpdo2_cob_id_override():
    assert sim.tpdo2_cob_id(1, 0x2A1) == 0x2A1


def test_node_frames_order_and_heartbeat():
    frames = sim.node_frames(2, 40, heartbeat=True)
    assert [cob for cob, _ in frames] == [0x90, 0x282, 0x702]
    assert frames[0][1] == b""
    assert frames[2][1] == bytes([0x05])


def test_node_frames_no_heartbeat_by_default():
    frames = sim.node_frames(1, 40)
    assert [cob for cob, _ in frames] == [0x80, 0x281]


def test_heatsink_is_motor_minus_15():
    assert sim.node_frames(1, 45)[1][1][2] == 30


def test_heatsink_fixed_on_sensor_fault():
    assert sim.node_frames(1, 250, sensor_fault=True)[1][1][2] == 30
    assert sim.node_frames(1, -50, sensor_fault=True)[1][1][2] == 30


def test_motor_clamped_to_sensor_range():
    high = sim.node_frames(1, 400)[1][1]
    low = sim.node_frames(1, -400)[1][1]
    assert high[0:2] == bytes([0xFA, 0x00])
    assert low[0:2] == bytes([0xCE, 0xFF])


def test_warmup_profile():
    temp_at = sim.make_scenario("warmup")
    assert temp_at(0) == 20
    assert temp_at(60) == 95
    assert temp_at(120) == 30
    assert temp_at(200) == 30


def test_steady_uses_temp():
    assert sim.make_scenario("steady", temp=45)(12.3) == 45


def test_hover_stays_within_three_degrees():
    temp_at = sim.make_scenario("hover", temp=50)
    values = [temp_at(t / 10) for t in range(0, 400)]
    assert min(values) >= 47
    assert max(values) <= 53


def test_dropout_returns_none_in_window():
    temp_at = sim.make_scenario("dropout", temp=45)
    assert temp_at(25) is None
    assert temp_at(10) == 45
    assert temp_at(40) == 45


def test_sensor_scenarios_are_constant():
    assert sim.make_scenario("sensor-open")(5) == 250
    assert sim.make_scenario("sensor-short")(5) == -50


def test_noisy_same_seed_same_sequence():
    a = sim.make_scenario("noisy", temp=45, seed=7)
    b = sim.make_scenario("noisy", temp=45, seed=7)
    times = [i * 0.25 for i in range(200)]
    assert [a(t) for t in times] == [b(t) for t in times]


def test_noisy_stays_within_one_degree_of_temp():
    temp_at = sim.make_scenario("noisy", temp=45, seed=1)
    values = [temp_at(i * 0.25) for i in range(200)]
    assert all(44 <= v <= 46 for v in values)


@pytest.mark.parametrize("name", sim.SCENARIOS)
def test_every_scenario_in_sensor_range(name):
    temp_at = sim.make_scenario(name, temp=45, seed=1)
    for i in range(0, 400):
        value = temp_at(i * 0.5)
        if value is not None:
            assert sim.MOTOR_MIN <= value <= sim.MOTOR_MAX


def test_unknown_scenario_rejected():
    with pytest.raises(ValueError):
        sim.make_scenario("nope")


def _frames(name, ticks, nodes=(1, 2), temp=45, seed=1, rate_ms=250, cob_id=None):
    temp_at = sim.make_scenario(name, temp, seed)
    return {k: sim.tick_frames(k, nodes, name, temp_at, rate_ms, cob_id)
            for k in ticks}


def test_heartbeat_every_second_at_250ms():
    frames = _frames("steady", range(40), nodes=(1,))
    beat_ticks = [k for k, fs in frames.items() if any(c == 0x701 for c, _ in fs)]
    assert beat_ticks == [0, 4, 8, 12, 16, 20, 24, 28, 32, 36]


def test_heartbeat_every_ticks_for_rate():
    assert sim.heartbeat_every_ticks(250) == 4
    assert sim.heartbeat_every_ticks(1000) == 1
    assert sim.heartbeat_every_ticks(2000) == 1


def test_both_nodes_tick_frame_order():
    fs = sim.tick_frames(1, (1, 2), "steady", sim.make_scenario("steady", 45), 250)
    assert [c for c, _ in fs] == [0x80, 0x281, 0x90, 0x282]


def test_node2_is_node1_minus_10():
    frames = _frames("warmup", range(0, 400, 7), nodes=(1, 2))
    for k, fs in frames.items():
        tpdo1 = next(d for c, d in fs if c == 0x281)
        tpdo2 = next(d for c, d in fs if c == 0x282)
        m1 = struct.unpack("<h", tpdo1[0:2])[0]
        m2 = struct.unpack("<h", tpdo2[0:2])[0]
        assert m2 == m1 - 10, k


def test_sensor_short_node2_clamps_to_minus_50():
    fs = sim.tick_frames(3, (1, 2), "sensor-short", sim.make_scenario("sensor-short"), 250)
    tpdo2 = next(d for c, d in fs if c == 0x282)
    assert tpdo2[0:2] == bytes([0xCE, 0xFF])
    assert tpdo2[2] == 30


def test_noisy_same_seed_same_frames():
    ticks = list(range(120))
    first = _frames("noisy", ticks, seed=5)
    second = _frames("noisy", ticks, seed=5)
    assert first == second


def test_dropout_emits_no_frames_in_window():
    frames = _frames("dropout", range(0, 160), nodes=(1, 2), temp=45)
    for k in range(80, 140):             # 20 s <= t < 35 s at 250 ms
        assert frames[k] == [], k
    assert frames[79] != [] and frames[140] != []


def test_tick_frames_match_node_frames_for_node1():
    fs = sim.tick_frames(0, (1,), "steady", sim.make_scenario("steady", 45), 250)
    assert fs == sim.node_frames(1, 45, heartbeat=True)
