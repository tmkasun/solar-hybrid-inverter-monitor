# JK BMS BLE-to-MQTT monitor & controller

An ESP32 bridge connects to a JK BMS over BLE and forwards binary frames over
Wi-Fi/MQTT. Docker runs Eclipse Mosquitto, a Python FastAPI service, and the
React/TypeScript dashboard on your home server. Python owns protocol decoding,
checksums, cached state, verified controls, and SQLite history.

## Start the server

Requires Docker Engine and Compose v2.24.4+ (the optional development override
uses `!override`). MQTT uses two accounts: `bridge` for the ESP32 and `backend`
for the API. The supplied ACL limits each account to its required topics.

```sh
cp .env.example .env
# Create the backend MQTT account; enter the same password in .env.
docker run --rm -it --user "$(id -u):$(id -g)" \
  -v "$PWD/mosquitto:/mosquitto/config" eclipse-mosquitto:2 \
  mosquitto_passwd -c /mosquitto/config/passwords backend
# Add the bridge account; enter its password in the ESP32 config.
docker run --rm -it --user "$(id -u):$(id -g)" \
  -v "$PWD/mosquitto:/mosquitto/config" eclipse-mosquitto:2 \
  mosquitto_passwd /mosquitto/config/passwords bridge
chmod 644 mosquitto/passwords
# Generate the dashboard admin hash (interactive, no plaintext in command history).
ADMIN_PASSWORD_HASH=pending docker compose run --rm --no-deps api python -c \
  'import bcrypt,getpass; print(bcrypt.hashpw(getpass.getpass().encode(),bcrypt.gensalt()).decode())'
```

Set `MQTT_PASSWORD` and `ADMIN_PASSWORD_HASH` in `.env`; put the bcrypt hash
inside single quotes to preserve its `$` characters. The inline placeholder only
allows Compose to run the hash generator; store the generated hash in `.env`
before starting the stack. Keep the MQTT username `backend`
unless you also edit `mosquitto/acl`. Password files and local configs are ignored
by Git.

```sh
docker compose config --quiet
docker compose up -d --build
docker compose logs -f api mosquitto
```

Open `http://SERVER_IP/`. TCP 1883 is published for the ESP32; only the web server
publishes HTTP, and the API stays on the private Docker bridge. Mosquitto config
is a persistent read-only bind mount; MQTT data and SQLite use named volumes.
No host device mounts or Bluetooth access are needed. Use `SECURE_COOKIES=true`
when serving the UI through HTTPS. Monitoring is public within the LAN; switch
writes require the dashboard admin login plus a CSRF header.

The dashboard remains installable as a PWA when served over HTTPS (or localhost).
Only static app files are cached. Live readings, API responses, and controls
require a connection. Updates wait for pending controls to finish. English,
Sinhala, and Tamil language selection remains available; new labels without a
translation fall back to English.

For separate frontend hosting through Traefik, use `compose.ui.yaml` with
`.env.ui.example`. Set `BMS_API_UPSTREAM` to the home-server API address and
publish the API only on the appropriate private interface. The nginx proxy
forwards SSE immediately, without buffering.

## Build and flash the ESP32

The firmware in [`jkbms-esp32`](jkbms-esp32/README.md) is a stateless BLE-to-MQTT
bridge. It connects to JK BMS service `0xFFE0`, subscribes to characteristic
`0xFFE1`, assembles notification frames, and forwards binary commands back to that
characteristic using writes without response. Python handles all checksums,
decoding, startup requests, switch verification, and historical storage.

### Hardware and dependencies

The supported target is **classic ESP32 / magicbit**, Arduino, with the
`min_spiffs.csv` partition layout. S3/C3 are not additional verified targets.
The last verified build resolved Espressif32 9.0.0 / Arduino 4.0.0,
NimBLE-Arduino 1.4.3, AsyncMqttClient 0.9.0, and AsyncTCP 1.1.1. Version ranges
remain in [`platformio.ini`](jkbms-esp32/platformio.ini), so subsequent dependency
resolution may differ. AsyncMqttClient supplies the required QoS 1 publications.
Adafruit display libraries remain configured, but firmware does not drive an OLED.

You need PlatformIO Core (`pio`) or its VS Code extension, a USB data connection
to the ESP32, and Wi-Fi access to the home server's MQTT port `1883`. The server
stack and its `bridge` MQTT account should be configured before commissioning.

### Configure, compile, and upload

Run these commands from the repository root:

```sh
cp jkbms-esp32/include/config.h.example jkbms-esp32/include/config.h
```

Edit the new `config.h` using the settings in
[`config.h.example`](jkbms-esp32/include/config.h.example):

- `WIFI_SSID` / `WIFI_PASSWORD`: the Wi-Fi network the ESP32 will join.
- `MQTT_HOST` / `MQTT_PORT`: the home server's LAN IP or resolvable hostname and
  port, normally `1883`. Docker's internal `mosquitto` hostname is for the API;
  the ESP32 needs an address reachable from Wi-Fi.
- `MQTT_USERNAME` / `MQTT_PASSWORD`: the broker's **bridge** account, separate
  from the backend MQTT account and dashboard admin password.
- `BMS_MAC`: the preferred BMS address. Set it to `""` to scan for an exact
  `BMS_NAME` match; the name is ignored when a MAC is configured.

Real credentials are ignored by Git. A build without `config.h` falls back to
example values so CI can compile; configure real credentials before flashing.
Changes to these settings require rebuilding and uploading the firmware.

```sh
pio run -d jkbms-esp32 -e magicbit
pio run -d jkbms-esp32 -e magicbit -t upload
pio device monitor -d jkbms-esp32
```

The configured upload port is `/dev/ttyUSB0` and serial speed is `115200`.
For a different USB device, override the upload and monitor ports:

```sh
pio run -d jkbms-esp32 -e magicbit -t upload --upload-port /dev/ttyUSB1
pio device monitor -d jkbms-esp32 --port /dev/ttyUSB1 --baud 115200
```

### Runtime behavior and first checks

BLE connection attempts run in a worker, keeping Wi-Fi/MQTT responsive, with a
five-second connection timeout and failed-attempt backoff from 1–30 seconds.
MQTT reconnects independently with backoff; Wi-Fi reconnect attempts run every
ten seconds while disconnected. Wi-Fi power saving is disabled, and a 15-second
hardware task watchdog supervises both the Arduino loop and BLE worker.

The bridge forwards complete 300-byte frames and 20-byte hardware ACKs, including
frames split across several notifications or combined in one notification.
It does not decode record types or generate BMS initialization commands. Python
sends `0x97` and `0x96` requests through MQTT to start the BMS stream after connection.
Keep the backend running when checking for telemetry.

The bridge uses clean MQTT sessions, retained health messages, and retained
`offline` as its Last Will. It republishes both health statuses on reconnect.
Bounded queues hold eight incoming frames and four outgoing commands. Commands
expire after one second, retained commands are rejected, and generation counters
prevent queued traffic crossing BLE/MQTT reconnections. There is no offline
battery-history buffer.

After upload, look for `MQTT connected` and `BMS BLE connected` in the serial
monitor; either can appear first. In the dashboard, check that both health badges
are connected and telemetry is fresh, then compare readings against the JK app.
The backend uses **JK02_24S** based on the previous implementation and fixtures;
confirm that layout on the physical BMS before commissioning controls.

Run the framing checks without a board using:

```sh
sh jkbms-esp32/test-framing.sh
```

For source structure, transport details, troubleshooting, and hardware validation,
see the [firmware README](jkbms-esp32/README.md). Agent maintenance guidance is in
[`jkbms-esp32/SKILL.md`](jkbms-esp32/SKILL.md).

## MQTT and protocol

| Topic | Payload | QoS | Retained |
| --- | --- | --- | --- |
| `jkbms/bridge/status` | `online` / `offline` | 1 | Yes |
| `jkbms/bms/status` | `connected` / `disconnected` | 1 | Yes |
| `jkbms/bms/telemetry` | Raw 300-byte notification frame | 0 | No |
| `jkbms/bms/cmd` | Raw 20-byte command | 1 | No |
| `jkbms/bms/ack` | Raw 20-byte `0xC8` hardware ACK | 1 | No |

The bridge sets retained `offline` as its LWT. It republishes both health states
on MQTT reconnection. A stale retained BLE `connected` value does not imply the
bridge is online; the backend and UI gate health on both statuses and the MQTT
connection. Telemetry becomes stale after ten seconds (configurable).

The initial codec explicitly targets **JK02_24S**, based on the existing backend
configuration and its eight-cell fixtures. This name describes the wire layout,
not the number of installed cells. There is no heuristic fallback to JK02_32S.
Confirm layout against real readings before commissioning controls. See the
[protocol reference](https://github.com/syssi/esphome-jk-bms/blob/main/docs/protocol-design-ble.md).

The raw 300-byte topic also carries settings (`0x01`) and device-info (`0x03`)
frames. Python sends `0x97` and `0x96` requests after BLE connects or MQTT
reconnects to initialize streaming. The bridge does not generate these requests
or validate checksums. Python validates exact lengths, headers and additive
sum8 checksums; only cell-info (`0x02`) frames update telemetry. Device-info
credentials are never cached, logged, or exposed through the API.

Cell extrema are computed from enabled cell voltages. Current and power are
signed: positive means charging, negative means discharging. Disconnected
probe sentinel `-2000` becomes `null`. MOSFET telemetry states represent actual
operation; balancer enablement comes from settings and remains separate from
active balancing. The UI highlights min/max cells, without claiming that those
particular cells are balancing.

## HTTP API

- `GET /api/health`: process and connection health; broker failure does not stop HTTP.
- `GET /api/bms/state`: latest snapshot, nullable telemetry, health flags,
  `telemetry_stale`, error and revision. Cached readings remain visible when stale.
- `GET /api/bms/stream`: SSE JSON snapshots on telemetry/settings/status changes,
  an immediate snapshot on connect, and 15-second heartbeats. Slow clients receive
  the latest snapshot. EventSource reconnects automatically.
- `POST /api/auth/login`: `{ "password": "…" }`; sets an eight-hour HttpOnly,
  SameSite=Strict cookie and returns `csrf_token`. Sessions expire server-side.
- `POST /api/auth/logout`: authenticated cookie and `X-CSRF-Token` required.
- `POST /api/bms/switch`: `{ "target": "charge|discharge|balancer", "state": true }`;
  authenticated cookie and `X-CSRF-Token` required. `state` must be a JSON boolean.
- `GET /api/bms/history?range=1h|6h|24h|7d|30d`: defaults to 24h. Alternatively use
  timezone-aware `start` and `end` together for at most 30 days. `max_points`
  defaults to 600 (10–2000); returns `{ start, end, samples }`.

Switch commands use registers `0x1D`, `0x1E`, `0x1F`, length four, little-endian
uint32 0/1, zero padding and sum8. The server serializes initialization and
controls, waits 1.5 seconds for an ACK with two retries, then waits up to
2.5 seconds for fresh evidence. Charge/discharge require newer cell telemetry;
balancer requires a fresh settings request/read-back because an enabled idle
balancer is not actively balancing. Success returns the verified snapshot.

Errors distinguish `503` disconnected/publish failure, `409` busy/stale telemetry,
BMS rejection or state mismatch, and `504` ACK/read-back timeout. The UI confirms
before disabling charge/discharge, shows a pending spinner, and reports the
result. An ACK has no transaction ID; commands are serialized and delayed ACKs
are drained, but fresh read-back is always required for success. QoS 1 may
redeliver idempotent writes. A timeout never establishes that a switch stayed
unchanged: inspect fresh telemetry/settings before retrying.

A single backend process owns the MQTT session, cache, SSE subscribers, and
command lock. Run one uvicorn worker / one API replica for this single BMS.

## History, backups and development

The database stores fresh connected telemetry every 20 seconds (configurable
15–30 seconds). Repeated timestamps are not duplicated. Queries bucket records
in SQLite, average pack metrics, preserve min/max cell extrema and maximum cell
delta, and return the latest switch state per bucket. Data persists across
container restarts. No automatic data deletion is performed.

The new database defaults to `/data/jkbms.db` and uses BMS-specific tables.
Existing historical databases are not migrated into BMS records; retain their
old volumes/backups separately. `scripts/backup` and `scripts/restore` use
SQLite's backup API. The restore script stops the API, restores through a one-off container, and
restarts it after success. Never use `docker compose down -v` when retaining
data.

```sh
python3 -m venv backend/.venv
backend/.venv/bin/pip install -r backend/requirements-dev.txt
backend/.venv/bin/python -m pytest backend/tests -q
backend/.venv/bin/ruff check backend
npm --prefix frontend ci
npm --prefix frontend test
npm --prefix frontend run build
# Optional: expose backend on localhost:8000 and web on :8080.
docker compose -f docker-compose.yml -f compose.dev.yaml up --build
# Local Vite development proxies /api (including SSE) to localhost:8000.
npm --prefix frontend run dev
```

For a local API against a separately running broker, set `MQTT_HOST`,
`MQTT_USERNAME`, `MQTT_PASSWORD`, `DATABASE_PATH` and `ADMIN_PASSWORD_HASH`, then
run `backend/.venv/bin/uvicorn app.main:app --app-dir backend --reload`.
The backend tests use injected publishers and binary fixtures; no hardware or
broker is required. Firmware framing tests run with
`sh jkbms-esp32/test-framing.sh` and require a C++ compiler.

Commissioning: compare pack voltage, signed current, cells, temperatures and SOC
with the JK app; test broker/BLE recovery and stale-state handling; then test each
switch under appropriate operating conditions. Build and fixture checks cannot
establish radio reliability or the physical pack's exact firmware behavior.
