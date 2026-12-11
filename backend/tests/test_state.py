import asyncio
import time

import pytest

from app.config import Settings
from app.state import BmsState, ControlError, TOPIC
from conftest import ack, seal, settings_frame


async def ready(frame):
    state = BmsState(Settings())
    # Set health directly to isolate controls from automatic bootstrap in these tests.
    state.mqtt_connected = state.bridge_online = state.bms_connected = True
    state.ack_timeout = 0.02
    state.verify_timeout = 0.04
    await state.receive(TOPIC + "telemetry", frame)
    return state


@pytest.mark.asyncio
async def test_switch_needs_post_ack_telemetry(frame):
    state = await ready(frame)

    async def publish(command):
        await state.receive(TOPIC + "ack", ack())

        async def later():
            await asyncio.sleep(0.001)
            updated = bytearray(frame)
            updated[166] = 0
            await state.receive(TOPIC + "telemetry", seal(updated))

        asyncio.create_task(later())

    state.publisher = publish
    result = await state.switch("charge", False)
    assert result["ok"] and result["verified_by"] == "telemetry"


@pytest.mark.asyncio
async def test_ack_alone_is_not_success_even_if_cached_state_matches(frame):
    state = await ready(frame)

    async def publish(command):
        await state.receive(TOPIC + "ack", ack())

    state.publisher = publish
    with pytest.raises(ControlError) as error:
        await state.switch("charge", True)
    assert error.value.status == 504 and error.value.code == "verification_timeout"


@pytest.mark.asyncio
async def test_ack_timeout_retries_twice(frame):
    state = await ready(frame)
    commands = []

    async def publish(command):
        commands.append(command)

    state.publisher = publish
    with pytest.raises(ControlError) as error:
        await state.switch("charge", False)
    assert len(commands) == 3
    assert error.value.code == "ack_timeout"


@pytest.mark.asyncio
async def test_rejected_command(frame):
    state = await ready(frame)

    async def publish(command):
        await state.receive(TOPIC + "ack", ack(False))

    state.publisher = publish
    with pytest.raises(ControlError) as error:
        await state.switch("discharge", False)
    assert error.value.status == 409 and error.value.code == "rejected"


@pytest.mark.asyncio
async def test_mismatched_state(frame):
    state = await ready(frame)

    async def publish(command):
        await state.receive(TOPIC + "ack", ack())

        async def later():
            await asyncio.sleep(0.001)
            await state.receive(TOPIC + "telemetry", frame)

        asyncio.create_task(later())

    state.publisher = publish
    with pytest.raises(ControlError) as error:
        await state.switch("charge", False)
    assert error.value.status == 409 and error.value.code == "state_mismatch"


@pytest.mark.asyncio
async def test_balancer_settings_readback_independent_of_activity(frame):
    state = await ready(frame)

    async def publish(command):
        if command[4] == 0x1F:
            await state.receive(TOPIC + "ack", ack())
        else:
            assert command[4] == 0x96
            await state.receive(TOPIC + "telemetry", settings_frame(True))

    state.publisher = publish
    result = await state.switch("balancer", True)
    assert result["verified_by"] == "settings"
    assert result["snapshot"]["telemetry"]["balancer_enabled"]
    assert not result["snapshot"]["telemetry"]["balancing_active"]


@pytest.mark.asyncio
async def test_disconnect_unblocks_command_and_invalidates_cache(frame):
    state = await ready(frame)

    async def publish(command):
        await state.receive(TOPIC + "status", b"disconnected")

    state.publisher = publish
    with pytest.raises(ControlError) as error:
        await state.switch("charge", False)
    assert error.value.status == 503
    assert state.snapshot()["telemetry_stale"]


@pytest.mark.asyncio
async def test_stale_and_busy_controls_are_rejected(frame):
    state = await ready(frame)

    async def publish(command):
        pass

    state.publisher = publish
    state.last_telemetry = time.monotonic() - 100
    with pytest.raises(ControlError) as error:
        await state.switch("charge", True)
    assert error.value.code == "stale_telemetry"
    async with state.command_lock:
        with pytest.raises(ControlError) as error:
            await state.switch("charge", True)
    assert error.value.code == "busy"


@pytest.mark.asyncio
async def test_invalid_and_retained_frames_do_not_replace_cache(frame):
    state = await ready(frame)
    previous = state.telemetry_revision
    await state.receive(TOPIC + "telemetry", frame, retained=True)
    await state.receive(TOPIC + "telemetry", b"bad")
    assert state.telemetry_revision == previous
    assert state.telemetry["soc_percent"] == 78
    assert state.last_error


@pytest.mark.asyncio
async def test_health_reconnect_bootstraps_and_sse_queue_coalesces(frame):
    state = BmsState(Settings())
    commands = []

    async def publish(command):
        commands.append(command[4])
        await state.receive(TOPIC + "ack", ack())

    state.publisher = publish
    queue = asyncio.Queue(maxsize=1)
    state.listeners.add(queue)
    await state.broker_status(True)
    await state.receive(TOPIC + "status", b"connected", retained=True)
    await state.receive("jkbms/bridge/status", b"online", retained=True)
    await state.bootstrap_task
    assert commands == [0x97, 0x96]
    await state.receive(TOPIC + "telemetry", frame)
    latest = queue.get_nowait()
    assert latest["telemetry"]["soc_percent"] == 78 and not latest["telemetry_stale"]
    await state.receive("jkbms/bridge/status", b"offline")
    assert state.snapshot()["telemetry_stale"]
    await state.close()
