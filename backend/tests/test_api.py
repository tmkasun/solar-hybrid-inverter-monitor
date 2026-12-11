import asyncio

import bcrypt
import httpx
import pytest

from app.config import Settings
from app.main import create_app


@pytest.mark.asyncio
async def test_auth_snapshot_and_validation(tmp_path):
    config = Settings(
        database_path=str(tmp_path / "bms.db"),
        admin_password_hash=bcrypt.hashpw(b"test", bcrypt.gensalt(rounds=4)).decode(),
    )
    app = create_app(config, enable_mqtt=False)
    async with (
        app.router.lifespan_context(app),
        httpx.AsyncClient(
            transport=httpx.ASGITransport(app=app), base_url="http://test"
        ) as client,
    ):
        assert (await client.get("/api/bms/state")).json()["telemetry"] is None
        assert (await client.get("/api/health")).json()["ok"]
        assert (
            await client.post(
                "/api/bms/switch", json={"target": "charge", "state": True}
            )
        ).status_code == 401
        assert (
            await client.post("/api/auth/login", json={"password": "wrong"})
        ).status_code == 401
        token = (
            await client.post("/api/auth/login", json={"password": "test"})
        ).json()["csrf_token"]
        assert (
            await client.post(
                "/api/bms/switch", json={"target": "charge", "state": True}
            )
        ).status_code == 403
        headers = {"X-CSRF-Token": token}
        assert (
            await client.post(
                "/api/bms/switch",
                headers=headers,
                json={"target": "other", "state": True},
            )
        ).status_code == 422
        assert (
            await client.post(
                "/api/bms/switch",
                headers=headers,
                json={"target": "charge", "state": "true"},
            )
        ).status_code == 422
        assert (
            await client.post(
                "/api/bms/switch",
                headers=headers,
                json={"target": "charge", "state": True},
            )
        ).status_code == 503
        assert (
            await client.post("/api/auth/logout", headers=headers)
        ).status_code == 200
        assert (
            await client.post(
                "/api/bms/switch",
                headers=headers,
                json={"target": "charge", "state": True},
            )
        ).status_code == 401
        assert (await client.get("/api/status")).status_code == 404


@pytest.mark.asyncio
async def test_history_validation(tmp_path):
    app = create_app(
        Settings(database_path=str(tmp_path / "bms.db")), enable_mqtt=False
    )
    async with (
        app.router.lifespan_context(app),
        httpx.AsyncClient(
            transport=httpx.ASGITransport(app=app), base_url="http://test"
        ) as client,
    ):
        for range in ["1h", "6h", "24h", "7d", "30d"]:
            assert (
                await client.get("/api/bms/history", params={"range": range})
            ).json()["samples"] == []
        for params in [
            {"range": "2h"},
            {"start": "2026-01-01T00:00:00Z"},
            {"start": "2026-01-01", "end": "2026-01-02"},
            {"start": "2026-01-02T00:00:00Z", "end": "2026-01-01T00:00:00Z"},
            {"start": "2026-01-01T00:00:00Z", "end": "2026-03-01T00:00:00Z"},
            {
                "range": "1h",
                "start": "2026-01-01T00:00:00Z",
                "end": "2026-01-02T00:00:00Z",
            },
        ]:
            assert (
                await client.get("/api/bms/history", params=params)
            ).status_code == 422


def test_sse_initial_snapshot_and_cleanup(tmp_path):
    app = create_app(
        Settings(database_path=str(tmp_path / "bms.db")), enable_mqtt=False
    )
    endpoint = next(
        route.endpoint for route in app.routes if route.path == "/api/bms/stream"
    )

    async def read():
        response = await endpoint()
        stream = response.body_iterator
        first = await anext(stream)
        assert first.startswith("data: ") and '"telemetry": null' in first
        assert len(app.state.bms.listeners) == 1
        await app.state.bms.notify()
        update = await anext(stream)
        assert '"revision": 1' in update
        await stream.aclose()
        assert not app.state.bms.listeners

    asyncio.run(read())
