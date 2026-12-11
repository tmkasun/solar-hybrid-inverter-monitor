import struct

import pytest

from app.jk02 import (
    decode_ack,
    decode_settings,
    decode_telemetry,
    switch_command,
    validate_frame,
)
from conftest import ack, seal, settings_frame


def test_decodes_known_24s_frame(frame):
    data = decode_telemetry(frame)
    assert data["cell_count"] == 8
    assert data["min_cell_index"] == 5 and data["max_cell_index"] == 4
    assert data["cell_delta_mv"] == 5
    assert data["pack_voltage_v"] == 26.588
    assert data["pack_current_a"] == -6.25
    assert data["pack_power_w"] == -166.175
    assert data["soc_percent"] == 78
    assert data["remaining_capacity_ah"] == 93.6
    assert data["nominal_capacity_ah"] == 120
    assert data["cycle_count"] == 42 and data["cycle_capacity_ah"] == 3120
    assert data["mos_temperature_c"] == 32.1
    assert data["battery_t2_c"] == -5
    assert data["charge_enabled"] and data["discharge_enabled"]
    assert not data["balancing_active"]
    assert "balancer_enabled" not in data


@pytest.mark.parametrize(
    "target,register", [("charge", 0x1D), ("discharge", 0x1E), ("balancer", 0x1F)]
)
@pytest.mark.parametrize("enabled", [True, False])
def test_switch_wire_contract(target, register, enabled):
    data = switch_command(target, enabled)
    assert len(data) == 20
    assert data[:6] == bytes([0xAA, 0x55, 0x90, 0xEB, register, 4])
    assert data[6:10] == int(enabled).to_bytes(4, "little")
    assert data[10:19] == bytes(9)
    assert data[19] == sum(data[:19]) & 255


def test_invalid_frames(frame):
    for bad in (
        frame[:-1],
        frame + b"x",
        b"xxxx" + frame[4:],
        frame[:-1] + bytes([frame[-1] ^ 1]),
    ):
        with pytest.raises(ValueError):
            validate_frame(bad)
    with pytest.raises(ValueError):
        decode_telemetry(settings_frame())


def test_settings_and_ack():
    assert decode_settings(settings_frame())["balancer_enabled"] is True
    assert decode_ack(ack()) is True
    assert decode_ack(ack(False)) is False
    with pytest.raises(ValueError):
        decode_ack(ack()[:-1])


def test_alarms_balance_and_unknown_temperature(frame):
    data = bytearray(frame)
    data[140] = 2
    struct.pack_into("<H", data, 136, (1 << 11) | (1 << 3))
    struct.pack_into("<h", data, 130, -2000)
    decoded = decode_telemetry(seal(data))
    assert decoded["balancing_active"]
    assert decoded["battery_t1_c"] is None
    assert decoded["alarm_bitmask"] == 2056
    assert decoded["alarms"] == [
        {"bit": 3, "label": "Unknown alarm bit 3"},
        {"bit": 11, "label": "Cell undervoltage"},
    ]
