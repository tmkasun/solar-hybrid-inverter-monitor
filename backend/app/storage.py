"""BMS-only SQLite history; callers run disk work outside the event loop."""

import json
import sqlite3
import threading
from datetime import datetime
from pathlib import Path

METRICS = (
    "pack_voltage_v",
    "pack_current_a",
    "pack_power_w",
    "soc_percent",
    "min_cell_voltage_v",
    "max_cell_voltage_v",
    "cell_delta_mv",
    "mos_temperature_c",
    "battery_t1_c",
    "battery_t2_c",
    "charge_enabled",
    "discharge_enabled",
    "balancer_enabled",
    "balancing_active",
)


class Storage:
    def __init__(self, path: str):
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self.connection = sqlite3.connect(path, check_same_thread=False)
        self.connection.row_factory = sqlite3.Row
        columns = ", ".join(f"{key} REAL" for key in METRICS)
        self.connection.executescript(f"""
            PRAGMA journal_mode=WAL;
            CREATE TABLE IF NOT EXISTS bms_samples (
                captured_at TEXT PRIMARY KEY, {columns}
            );
            CREATE TABLE IF NOT EXISTS bms_audit (
                id INTEGER PRIMARY KEY, occurred_at TEXT NOT NULL, detail TEXT NOT NULL
            );
        """)
        self.connection.commit()

    def add_sample(self, data: dict):
        columns = ("captured_at", *METRICS)
        with self.lock:
            self.connection.execute(
                f"INSERT OR IGNORE INTO bms_samples ({','.join(columns)}) VALUES ({','.join('?' for _ in columns)})",
                tuple(data.get(key) for key in columns),
            )
            self.connection.commit()

    def audit(self, occurred_at: str, detail: dict):
        with self.lock:
            self.connection.execute(
                "INSERT INTO bms_audit(occurred_at, detail) VALUES (?, ?)",
                (occurred_at, json.dumps(detail)),
            )
            self.connection.commit()

    def history(self, start: str, end: str, max_points: int = 600) -> list[dict]:
        # Aggregate inside SQLite so a 30-day request does not load every row into Python.
        span = (
            datetime.fromisoformat(end) - datetime.fromisoformat(start)
        ).total_seconds()
        bucket = max(1, int(span / max_points) + 1)
        aggregates = []
        for key in METRICS:
            function = (
                "MIN"
                if key == "min_cell_voltage_v"
                else "MAX"
                if key in ("max_cell_voltage_v", "cell_delta_mv", "balancing_active")
                else "AVG"
            )
            # Switch states are the most recent observation in each bucket, not averages.
            if key in ("charge_enabled", "discharge_enabled", "balancer_enabled"):
                aggregates.append(f"MAX(last_{key}) AS {key}")
            else:
                aggregates.append(f"{function}({key}) AS {key}")
        switches = ("charge_enabled", "discharge_enabled", "balancer_enabled")
        latest = ", ".join(
            f"FIRST_VALUE({key}) OVER (PARTITION BY bucket_id ORDER BY captured_at DESC) AS last_{key}"
            for key in switches
        )
        with self.lock:
            rows = self.connection.execute(
                f"""
                WITH bucketed AS (
                    SELECT *, CAST((unixepoch(captured_at) - unixepoch(?)) / ? AS INTEGER) AS bucket_id
                    FROM bms_samples WHERE captured_at >= ? AND captured_at <= ?
                ), latest_states AS (SELECT *, {latest} FROM bucketed)
                SELECT MAX(captured_at) AS captured_at, {", ".join(aggregates)}
                FROM latest_states GROUP BY bucket_id ORDER BY captured_at
            """,
                (start, bucket, start, end),
            ).fetchall()
        return [dict(row) for row in rows]

    def close(self):
        with self.lock:
            self.connection.close()
