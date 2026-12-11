import asyncio
import logging
import time
from datetime import datetime, timezone
from typing import Awaitable, Callable

from .config import Settings
from .jk02 import (
    build_command,
    decode_ack,
    decode_settings,
    decode_telemetry,
    switch_command,
    validate_frame,
)

logger = logging.getLogger(__name__)
TOPIC = "jkbms/bms/"


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat()


class ControlError(Exception):
    def __init__(self, status: int, code: str, message: str):
        self.status, self.code, self.message = status, code, message
        super().__init__(message)


class BmsState:
    def __init__(self, settings: Settings):
        self.settings = settings
        self.mqtt_connected = False
        self.bridge_online = False
        self.bms_connected = False
        self.telemetry: dict | None = None
        self.switches: dict = {"balancer_enabled": None}
        self.last_telemetry = 0.0
        self.telemetry_revision = 0
        self.settings_revision = 0
        self.generation = 0
        self.last_error: str | None = None
        self.revision = 0
        self.listeners: set[asyncio.Queue] = set()
        self.changed = asyncio.Condition()
        self.command_lock = asyncio.Lock()
        self.ack_waiter: asyncio.Future | None = None
        self.publisher: Callable[[bytes], Awaitable[None]] | None = None
        self.bootstrap_task: asyncio.Task | None = None
        self.ack_timeout = 1.5
        self.verify_timeout = 2.5

    def fresh(self):
        return (
            self.telemetry is not None
            and self.mqtt_connected
            and self.bridge_online
            and self.bms_connected
            and time.monotonic() - self.last_telemetry <= self.settings.stale_seconds
        )

    def snapshot(self):
        return {
            "revision": self.revision,
            "stale_after_seconds": self.settings.stale_seconds,
            "mqtt_connected": self.mqtt_connected,
            "bridge_online": self.bridge_online,
            "bms_connected": self.bms_connected,
            "telemetry_stale": not self.fresh(),
            "error": self.last_error,
            "telemetry": {**self.telemetry, **self.switches}
            if self.telemetry
            else None,
        }

    async def notify(self):
        self.revision += 1
        snapshot = self.snapshot()
        for queue in self.listeners:
            if queue.full():
                queue.get_nowait()
            queue.put_nowait(snapshot)
        async with self.changed:
            self.changed.notify_all()

    async def invalidate(self):
        self.generation += 1
        self.switches = {"balancer_enabled": None}
        self.last_telemetry = 0
        if self.ack_waiter and not self.ack_waiter.done():
            self.ack_waiter.set_exception(
                ControlError(503, "disconnected", "BMS connection lost during command")
            )
        if self.bootstrap_task:
            self.bootstrap_task.cancel()
            self.bootstrap_task = None

    async def broker_status(self, connected: bool):
        await self.invalidate()
        self.mqtt_connected = connected
        # Retained BLE state alone is not sufficient until bridge status is received too.
        self.bridge_online = False
        self.bms_connected = False
        await self.notify()

    async def receive(self, topic: str, payload: bytes, retained: bool = False):
        if topic in ("jkbms/bridge/status", TOPIC + "status"):
            before = self.bridge_online and self.bms_connected
            if topic == "jkbms/bridge/status":
                if payload not in (b"online", b"offline"):
                    return
                self.bridge_online = payload == b"online"
            else:
                if payload not in (b"connected", b"disconnected"):
                    return
                self.bms_connected = payload == b"connected"
            after = self.bridge_online and self.bms_connected
            if not after:
                await self.invalidate()
            elif not before:
                self.start_bootstrap()
            await self.notify()
            return
        if retained or not (
            self.mqtt_connected and self.bridge_online and self.bms_connected
        ):
            return
        try:
            if topic == TOPIC + "ack":
                success = decode_ack(payload)
                if self.ack_waiter and not self.ack_waiter.done():
                    self.ack_waiter.set_result(success)
                return
            if topic != TOPIC + "telemetry":
                return
            frame_type = validate_frame(payload)
            if frame_type == 2:
                self.telemetry = {**decode_telemetry(payload), "captured_at": utc_now()}
                self.telemetry_revision += 1
                self.last_telemetry = time.monotonic()
                self.last_error = None
            elif frame_type == 1:
                self.switches = decode_settings(payload)
                self.settings_revision += 1
            elif frame_type == 3:
                # No device-info credentials are cached, exposed, or logged.
                return
            await self.notify()
        except ValueError as exc:
            self.last_error = str(exc)
            logger.warning("Rejected BMS frame: %s", exc)
            await self.notify()

    def start_bootstrap(self):
        if self.bootstrap_task:
            self.bootstrap_task.cancel()
        self.bootstrap_task = asyncio.create_task(self.bootstrap())

    async def bootstrap(self):
        try:
            async with self.command_lock:
                # Both requests are generated by Python; firmware knows no registers.
                for register in (0x97, 0x96):
                    await self.send_acked(build_command(register, length=0))
        except ControlError as exc:
            self.last_error = f"BMS initialization: {exc.message}"
            await self.notify()

    def check_connection(self, generation: int):
        if (
            generation != self.generation
            or not self.mqtt_connected
            or not self.bridge_online
            or not self.bms_connected
            or not self.publisher
        ):
            raise ControlError(503, "disconnected", "Bridge or BMS is disconnected")

    async def send_acked(self, command: bytes):
        generation = self.generation
        for _ in range(3):  # Initial attempt plus two retries. Writes are idempotent.
            self.check_connection(generation)
            waiter = asyncio.get_running_loop().create_future()
            self.ack_waiter = waiter
            try:
                async with asyncio.timeout(self.ack_timeout):
                    await self.publisher(command)
                    accepted = await asyncio.shield(waiter)
                if not accepted:
                    raise ControlError(409, "rejected", "BMS rejected the command")
                return
            except TimeoutError:
                pass
            except ControlError:
                raise
            except Exception as exc:
                raise ControlError(
                    503, "mqtt_unavailable", "MQTT command publish failed"
                ) from exc
            finally:
                if self.ack_waiter is waiter:
                    self.ack_waiter = None
                if not waiter.done():
                    waiter.cancel()
                elif not waiter.cancelled():
                    waiter.exception()  # Consume disconnect exceptions even if the caller was cancelled.
        raise ControlError(
            504, "ack_timeout", "No hardware acknowledgement after three attempts"
        )

    async def switch(self, target: str, enabled: bool):
        if self.command_lock.locked():
            raise ControlError(409, "busy", "Another BMS operation is in progress")
        async with self.command_lock:
            generation = self.generation
            self.check_connection(generation)
            if not self.fresh():
                raise ControlError(
                    409,
                    "stale_telemetry",
                    "Fresh telemetry is required before controlling the BMS",
                )
            await self.send_acked(switch_command(target, enabled))
            # Require evidence received after acknowledgement, never cached switch state.
            telemetry_revision, settings_revision = (
                self.telemetry_revision,
                self.settings_revision,
            )
            key = f"{target}_enabled"
            observed = False
            try:
                async with asyncio.timeout(self.verify_timeout):
                    if target == "balancer":
                        # Read-back can itself produce an ACK. It must not satisfy a later write.
                        try:
                            await self.publisher(build_command(0x96, length=0))
                        except Exception as exc:
                            raise ControlError(
                                503, "mqtt_unavailable", "MQTT read-back request failed"
                            ) from exc
                    async with self.changed:
                        while True:
                            self.check_connection(generation)
                            if target == "balancer":
                                newer = self.settings_revision > settings_revision
                                actual = self.switches.get(key)
                            else:
                                newer = self.telemetry_revision > telemetry_revision
                                actual = (self.telemetry or {}).get(key)
                            observed |= newer
                            if newer and actual is enabled:
                                return {
                                    "ok": True,
                                    "target": target,
                                    "state": enabled,
                                    "verified_by": "settings"
                                    if target == "balancer"
                                    else "telemetry",
                                    "snapshot": self.snapshot(),
                                }
                            await self.changed.wait()
            except TimeoutError as exc:
                if observed:
                    raise ControlError(
                        409,
                        "state_mismatch",
                        "BMS acknowledged but read-back did not match the requested state",
                    ) from exc
                raise ControlError(
                    504,
                    "verification_timeout",
                    "BMS acknowledged but no fresh read-back arrived",
                ) from exc
            finally:
                # ACKs carry no register/transaction ID. Serialize all traffic and let
                # delayed read-request ACKs drain before allowing a following write.
                await asyncio.sleep(0.55)

    async def close(self):
        if self.bootstrap_task:
            self.bootstrap_task.cancel()
            await asyncio.gather(self.bootstrap_task, return_exceptions=True)
