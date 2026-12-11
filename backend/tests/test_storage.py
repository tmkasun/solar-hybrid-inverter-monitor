from app.storage import Storage


def test_downsample_preserves_cell_extrema_and_latest_switch(tmp_path):
    storage = Storage(str(tmp_path / "bms.db"))
    for second, minimum, maximum, delta, charge in [
        (0, 3.1, 3.4, 300, False),
        (20, 3.2, 3.35, 150, True),
    ]:
        storage.add_sample(
            {
                "captured_at": f"2026-12-11T00:00:{second:02d}+00:00",
                "pack_voltage_v": 26,
                "pack_current_a": -5,
                "min_cell_voltage_v": minimum,
                "max_cell_voltage_v": maximum,
                "cell_delta_mv": delta,
                "charge_enabled": charge,
            }
        )
    rows = storage.history("2026-12-11T00:00:00+00:00", "2026-12-12T00:00:00+00:00", 10)
    assert len(rows) == 1
    assert rows[0]["min_cell_voltage_v"] == 3.1
    assert rows[0]["max_cell_voltage_v"] == 3.4
    assert rows[0]["cell_delta_mv"] == 300
    assert rows[0]["charge_enabled"] == 1
    assert rows[0]["captured_at"] == "2026-12-11T00:00:20+00:00"
    storage.close()
    reopened = Storage(str(tmp_path / "bms.db"))
    assert reopened.history(
        "2026-12-11T00:00:00+00:00", "2026-12-12T00:00:00+00:00", 10
    )
    reopened.close()
