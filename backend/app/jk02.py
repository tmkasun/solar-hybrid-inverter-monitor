"""JK02_24S codec. Layout is explicit; never guess it from actual cell count.

Reference: https://github.com/syssi/esphome-jk-bms/blob/main/docs/protocol-design-ble.md
The additive sum8 checksum is not a polynomial CRC.
"""

import struct

HEADER = b"\x55\xaa\xeb\x90"
COMMAND_HEADER = b"\xaa\x55\x90\xeb"
REGISTERS = {"charge": 0x1D, "discharge": 0x1E, "balancer": 0x1F}
ALARM_NAMES = {
    0: "Wire resistance",
    1: "MOSFET overtemperature",
    2: "Cell count mismatch",
    4: "Battery fully charged",
    5: "Pack overvoltage",
    6: "Charge overcurrent",
    7: "Charge short circuit",
    8: "Charge overtemperature",
    9: "Charge undertemperature",
    10: "Coprocessor communication",
    11: "Cell undervoltage",
    12: "Pack undervoltage",
    13: "Discharge overcurrent",
    14: "Discharge short circuit",
    15: "Discharge overtemperature",
}


def validate_frame(frame: bytes) -> int:
    if len(frame) != 300 or frame[:4] != HEADER:
        raise ValueError("Expected a 300-byte JK02 frame with valid header")
    if sum(frame[:299]) & 0xFF != frame[299]:
        raise ValueError("Invalid JK02 checksum")
    if frame[4] not in (1, 2, 3):
        raise ValueError("Unsupported JK02 frame type")
    return frame[4]


def build_command(register: int, value: int = 0, length: int = 4) -> bytes:
    frame = bytearray(20)
    frame[:4] = COMMAND_HEADER
    frame[4:6] = bytes((register, length))
    struct.pack_into("<I", frame, 6, value)
    frame[19] = sum(frame[:19]) & 0xFF
    return bytes(frame)


def switch_command(target: str, enabled: bool) -> bytes:
    return build_command(REGISTERS[target], int(enabled))


def decode_ack(frame: bytes) -> bool:
    if (
        len(frame) != 20
        or frame[:5] != COMMAND_HEADER + b"\xc8"
        or frame[5] != 1
        or sum(frame[:19]) & 0xFF != frame[19]
    ):
        raise ValueError("Invalid JK02 acknowledgement")
    return frame[6] == 1


def decode_settings(frame: bytes) -> dict:
    if validate_frame(frame) != 1:
        raise ValueError("Expected settings frame")
    return {
        "configured_charge_enabled": bool(frame[118]),
        "configured_discharge_enabled": bool(frame[122]),
        "balancer_enabled": bool(frame[126]),
    }


def decode_telemetry(frame: bytes) -> dict:
    if validate_frame(frame) != 2:
        raise ValueError("Expected cell telemetry frame")

    def u16(at):
        return struct.unpack_from("<H", frame, at)[0]

    def u32(at):
        return struct.unpack_from("<I", frame, at)[0]

    # Enabled cell mask occupies 54..57 in the 24S layout. Older frames can omit it.
    mask = u32(54)
    cells = [
        {
            "index": i + 1,
            "voltage_mv": u16(6 + i * 2),
            "voltage_v": u16(6 + i * 2) / 1000,
        }
        for i in range(24)
        if (mask & (1 << i) if mask else u16(6 + i * 2) > 0)
    ]
    if not cells or any(not 0 < c["voltage_mv"] < 6000 for c in cells):
        raise ValueError("Invalid JK02_24S cell data; verify BMS protocol layout")
    lowest = min(cells, key=lambda c: c["voltage_mv"])
    highest = max(cells, key=lambda c: c["voltage_mv"])
    voltage = u32(118) / 1000
    current = struct.unpack_from("<i", frame, 126)[0] / 1000
    soc = frame[141]
    if soc > 100:
        raise ValueError("Invalid SOC; verify BMS protocol layout")

    def temperature(at):
        raw = struct.unpack_from("<h", frame, at)[0]
        return None if raw == -2000 else raw / 10

    alarms = u16(136)
    return {
        "protocol": "JK02_24S",
        "cells": cells,
        "cell_count": len(cells),
        "min_cell_voltage_v": lowest["voltage_v"],
        "min_cell_index": lowest["index"],
        "max_cell_voltage_v": highest["voltage_v"],
        "max_cell_index": highest["index"],
        "cell_delta_mv": highest["voltage_mv"] - lowest["voltage_mv"],
        "pack_voltage_v": voltage,
        "pack_current_a": current,
        "pack_power_w": round(voltage * current, 3),
        "soc_percent": soc,
        "remaining_capacity_ah": u32(142) / 1000,
        "nominal_capacity_ah": u32(146) / 1000,
        "cycle_count": u32(150),
        "cycle_capacity_ah": u32(154) / 1000,
        "mos_temperature_c": temperature(134),
        "battery_t1_c": temperature(130),
        "battery_t2_c": temperature(132),
        "charge_enabled": bool(frame[166]),
        "discharge_enabled": bool(frame[167]),
        "balancing_active": frame[140] in (1, 2),
        "balance_current_a": struct.unpack_from("<h", frame, 138)[0] / 1000,
        "alarm_bitmask": alarms,
        "alarms": [
            {"bit": bit, "label": ALARM_NAMES.get(bit, f"Unknown alarm bit {bit}")}
            for bit in range(16)
            if alarms & (1 << bit)
        ],
    }
