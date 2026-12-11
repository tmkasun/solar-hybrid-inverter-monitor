import asyncio
import json
import logging
import secrets
import sqlite3
import time
from contextlib import asynccontextmanager
from datetime import datetime, timedelta, timezone
from typing import Literal

import bcrypt
from fastapi import Cookie, Depends, FastAPI, Header, HTTPException, Query, Response
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import StreamingResponse
from pydantic import BaseModel, ConfigDict, Field, StrictBool

from .config import Settings, settings
from .mqtt import mqtt_loop
from .state import BmsState, ControlError, utc_now
from .storage import Storage

logging.basicConfig(level=settings.log_level)
logger = logging.getLogger(__name__)
RANGES = {"1h": 1, "6h": 6, "24h": 24, "7d": 168, "30d": 720}


class SwitchRequest(BaseModel):
    model_config = ConfigDict(extra="forbid")
    target: Literal["charge", "discharge", "balancer"]
    state: StrictBool


class LoginRequest(BaseModel):
    password: str = Field(min_length=1, max_length=72)


async def sampling_loop(state: BmsState, storage: Storage):
    while True:
        await asyncio.sleep(state.settings.sample_seconds)
        if state.fresh():
            try:
                await asyncio.to_thread(
                    storage.add_sample, state.snapshot()["telemetry"]
                )
            except sqlite3.Error:
                logger.exception("Historical write failed; live monitoring continues")


async def freshness_loop(state: BmsState):
    was_fresh = state.fresh()
    while True:
        await asyncio.sleep(1)
        fresh = state.fresh()
        if fresh != was_fresh:
            was_fresh = fresh
            await state.notify()


def create_app(config: Settings = settings, *, enable_mqtt: bool = True):
    state = BmsState(config)
    sessions: dict[str, tuple[str, float]] = {}

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        storage = Storage(config.database_path)
        app.state.storage = storage
        tasks = [
            asyncio.create_task(sampling_loop(state, storage)),
            asyncio.create_task(freshness_loop(state)),
        ]
        if enable_mqtt:
            tasks.append(asyncio.create_task(mqtt_loop(state)))
        try:
            yield
        finally:
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)
            await state.close()
            # Join any in-flight SQLite writer before closing its connection.
            await asyncio.to_thread(storage.close)

    app = FastAPI(title="JK BMS Monitor", version="2.0.0", lifespan=lifespan)
    app.state.bms = state
    app.add_middleware(
        CORSMiddleware,
        allow_origins=["http://localhost:5173"],
        allow_credentials=True,
        allow_methods=["GET", "POST"],
        allow_headers=["Content-Type", "X-CSRF-Token"],
    )

    async def auth(
        jkbms_session: str | None = Cookie(default=None),
        x_csrf_token: str | None = Header(default=None),
    ):
        session = sessions.get(jkbms_session or "")
        if not session or session[1] < time.monotonic():
            sessions.pop(jkbms_session or "", None)
            raise HTTPException(401, "Login required")
        if not x_csrf_token or not secrets.compare_digest(session[0], x_csrf_token):
            raise HTTPException(403, "Invalid CSRF token")

    @app.get("/api/health")
    async def health():
        return {
            "ok": True,
            **{
                key: value
                for key, value in state.snapshot().items()
                if key != "telemetry"
            },
        }

    @app.get("/api/bms/state")
    async def snapshot():
        return state.snapshot()

    @app.get("/api/bms/stream")
    async def stream():
        async def events():
            queue = asyncio.Queue(maxsize=1)
            state.listeners.add(queue)
            try:
                yield f"data: {json.dumps(state.snapshot())}\n\n"
                while True:
                    try:
                        value = await asyncio.wait_for(queue.get(), timeout=15)
                        yield f"data: {json.dumps(value)}\n\n"
                    except TimeoutError:
                        yield ": heartbeat\n\n"
            finally:
                state.listeners.discard(queue)

        return StreamingResponse(
            events(),
            media_type="text/event-stream",
            headers={"Cache-Control": "no-cache", "X-Accel-Buffering": "no"},
        )

    @app.post("/api/auth/login")
    async def login(body: LoginRequest, response: Response):
        def verify():
            try:
                return bool(config.admin_password_hash) and bcrypt.checkpw(
                    body.password.encode(), config.admin_password_hash.encode()
                )
            except ValueError:
                return False

        if len(body.password.encode()) > 72 or not await asyncio.to_thread(verify):
            raise HTTPException(401, "Invalid credentials")
        # Bound session memory; expire server-side as well as in the browser.
        now = time.monotonic()
        for key in list(sessions):
            if sessions[key][1] <= now:
                sessions.pop(key)
        if len(sessions) >= 100:
            sessions.pop(next(iter(sessions)))
        session, csrf = secrets.token_urlsafe(32), secrets.token_urlsafe(32)
        sessions[session] = (csrf, now + 28800)
        response.set_cookie(
            "jkbms_session",
            session,
            httponly=True,
            samesite="strict",
            secure=config.secure_cookies,
            max_age=28800,
        )
        return {"csrf_token": csrf}

    @app.post("/api/auth/logout", dependencies=[Depends(auth)])
    async def logout(
        response: Response, jkbms_session: str | None = Cookie(default=None)
    ):
        sessions.pop(jkbms_session or "", None)
        response.delete_cookie("jkbms_session")
        return {"ok": True}

    @app.post("/api/bms/switch", dependencies=[Depends(auth)])
    async def switch(body: SwitchRequest):
        try:
            result = await state.switch(body.target, body.state)
        except ControlError as exc:
            result = {
                "ok": False,
                "code": exc.code,
                "message": exc.message,
                "target": body.target,
                "state": body.state,
            }
            await audit(result)
            raise HTTPException(exc.status, result) from exc
        await audit({key: value for key, value in result.items() if key != "snapshot"})
        return result

    async def audit(detail):
        try:
            await asyncio.to_thread(app.state.storage.audit, utc_now(), detail)
        except sqlite3.Error:
            logger.exception("Control audit write failed")

    @app.get("/api/bms/history")
    async def history(
        range: Literal["1h", "6h", "24h", "7d", "30d"] | None = None,
        start: datetime | None = None,
        end: datetime | None = None,
        max_points: int = Query(default=600, ge=10, le=2000),
    ):
        if start is not None or end is not None:
            if start is None or end is None or range is not None:
                raise HTTPException(422, "Provide start/end together, without range")
            if start.tzinfo is None or end.tzinfo is None:
                raise HTTPException(422, "start/end must include timezone offsets")
            start, end = start.astimezone(timezone.utc), end.astimezone(timezone.utc)
        else:
            end = datetime.now(timezone.utc)
            start = end - timedelta(hours=RANGES[range or "24h"])
        if not start < end or end - start > timedelta(days=30):
            raise HTTPException(422, "Time range must be positive and at most 30 days")
        samples = await asyncio.to_thread(
            app.state.storage.history, start.isoformat(), end.isoformat(), max_points
        )
        return {"start": start.isoformat(), "end": end.isoformat(), "samples": samples}

    return app


app = create_app()
