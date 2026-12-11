import struct

import pytest


@pytest.fixture
def frame():
    data = bytearray(300)
    data[:6] = b"\x55\xaa\xeb\x90\x02\x8c"
    for i, mv in enumerate([3322, 3324, 3323, 3326, 3321, 3324, 3325, 3323]):
        struct.pack_into("<H", data, 6 + 2 * i, mv)
    struct.pack_into("<I", data, 54, 255)
    struct.pack_into("<I", data, 118, 26588)
    struct.pack_into("<i", data, 126, -6250)
    for at, value in [(130, 294), (132, -50), (134, 321), (138, 10)]:
        struct.pack_into("<h", data, at, value)
    data[140], data[141] = 0, 78
    for at, value in [(142, 93600), (146, 120000), (150, 42), (154, 3120000)]:
        struct.pack_into("<I", data, at, value)
    data[166:168] = b"\x01\x01"
    return seal(data)


def seal(frame):
    frame = bytearray(frame)
    frame[-1] = sum(frame[:-1]) & 255
    return bytes(frame)


def ack(success=True):
    data = bytearray(20)
    data[:7] = b"\xaa\x55\x90\xeb\xc8\x01" + bytes([int(success)])
    return seal(data)


def settings_frame(balancer=True):
    data = bytearray(300)
    data[:5] = b"\x55\xaa\xeb\x90\x01"
    data[118] = data[122] = 1
    data[126] = int(balancer)
    return seal(data)
