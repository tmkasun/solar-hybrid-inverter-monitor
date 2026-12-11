# JK BMS FastAPI backend

See the [project README](../README.md) for Docker setup, MQTT ACLs, protocol,
authentication, HTTP endpoints, history, and development commands.

Modules: `jk02.py` is a pure JK02_24S codec; `state.py` owns connection state,
SSE updates and verified serialized controls; `mqtt.py` owns aiomqtt reconnection;
`storage.py` provides SQLite history; `main.py` manages FastAPI lifespan and routes.

No hardware access is required in the container. Use one API process for the one
BMS / fixed MQTT topic prefix. All blocking database and bcrypt work runs outside
the asyncio event loop.
