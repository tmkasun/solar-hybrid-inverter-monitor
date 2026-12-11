---
name: jkbms-esp32
description: Maintain this project's JK BMS ESP32 BLE-to-MQTT bridge and its Python integration. Use when changing firmware, binary framing, MQTT behavior, or verified BMS controls.
---

# JK BMS bridge architecture and maintenance

Preserve the separation between transport on the ESP32 and protocol/state management
in Python. Inspect the current implementation before changing its contracts. This
file records the resolved architecture; `Refactor.md` is the original request and
contains requirements that were superseded during implementation.

## Architecture

```text
JK BMS: BLE service FFE0 / characteristic FFE1
    ↕ notifications / writes without response
ESP32 magicbit: frame assembly, Wi-Fi, MQTT transport
    ↕ raw binary frames and retained connection statuses
Eclipse Mosquitto: Docker bridge network, LAN port 1883
    ↕ aiomqtt
Python FastAPI: codec, checksums, cache, command verification, SQLite
    ↕ HTTP snapshots/history/controls and SSE updates through nginx
React/TypeScript dashboard
```

- **ESP32 owns transport:** connect/reconnect, assemble frames, forward bytes,
  publish connection health, and recover from radio hangs. It keeps bounded RAM
  buffers and transport flags, plus one local current reading for the OLED, with
  no offline history. See the local-display exception below.
- **Python owns BMS semantics:** validate and decode frames, generate startup and
  switch commands, interpret hardware ACKs, verify read-back, cache state, broadcast
  SSE, and sample history. Apart from the local-display exception below, keep
  checksums and register logic in Python.
- **Frontend owns presentation:** show connection health and stale readings,
  consume SSE, request history, and submit authenticated controls. Confirm before
  disabling charge/discharge and wait for server verification before showing success.
- The backend runs as one process/replica for one BMS and the fixed topic prefix.
  Its in-memory command lock and cache are not shared between workers.
- Host services need no USB or Bluetooth access. Keep device access on the ESP32;
  inverter integrations and Raspberry Pi deployment assumptions were removed.

## MQTT contract

Payloads are literal status strings or raw bytes, without JSON, hex, or base64 wrapping.

| Topic | Publisher → subscriber | Payload | QoS | Retained |
| --- | --- | --- | --- | --- |
| `jkbms/bridge/status` | ESP32 → Python | `online` / `offline` | 1 | Yes |
| `jkbms/bms/status` | ESP32 → Python | `connected` / `disconnected` | 1 | Yes |
| `jkbms/bms/telemetry` | ESP32 → Python | 300-byte notification frame | 0 | No |
| `jkbms/bms/cmd` | Python → ESP32 | 20-byte command | 1 | No |
| `jkbms/bms/ack` | ESP32 → Python | 20-byte hardware `0xC8` ACK | 1 | No |

Configure retained `offline` as the bridge LWT. Republish both health statuses and
resubscribe to commands after MQTT reconnects. MQTT uses clean sessions; firmware
rejects retained commands. A retained BLE `connected` value alone does not establish
current bridge availability. Python also tracks broker connectivity and telemetry age.

The telemetry topic intentionally carries **all three** 300-byte record types:
settings (`byte[4] = 0x01`), cell telemetry (`0x02`), and device info (`0x03`).
Python distinguishes them. Device-info credentials must not enter API responses,
cached state, or logs.

The supplied Mosquitto ACL uses separate `bridge` and `backend` accounts. Check
[`../mosquitto/acl`](../mosquitto/acl) when changing topics or account names.

## Firmware invariants

- Target **classic ESP32 / `magicbit`**, Arduino, using
  [`platformio.ini`](platformio.ini). S3/C3 are not verified targets.
- Use NimBLE-Arduino 1.x and AsyncMqttClient with AsyncTCP. AsyncMqttClient replaced
  PubSubClient because outbound QoS 1 is required. Preserve the configured partition,
  upload port `/dev/ttyUSB0`, monitor speed `115200`, and build flags unless the task
  requires changing them. OLED libraries drive the built-in status display;
  display initialization failure must not prevent transport or sounds.
- Keep BLE scanning and synchronous connection attempts in `bleWorker`, leaving
  the Arduino loop responsive for Wi-Fi, MQTT publishing, and watchdog feeding.
  BLE connection timeout is five seconds; failed attempts back off from 1–30 seconds.
  Prefer a configured MAC; an empty MAC selects an exact advertised-name scan.
- Keep Wi-Fi minimum modem sleep enabled (`WiFi.setSleep(true)` and
  `WIFI_PS_MIN_MODEM`) before BLE initialization and across reconnects. The pinned
  Arduino 2.0.17 / ESP-IDF 4.4 framework can abort in `coex_core_enable` if modem
  sleep is disabled while using BLE. The 15-second hardware task watchdog
  supervises both the loop and BLE worker.
- Notification callbacks assemble and enqueue frames; the main loop publishes them.
  MQTT callbacks assemble and enqueue commands; the BLE worker writes them without
  response. Do not fabricate an ACK when a BLE write is accepted locally.
- The frame queue holds eight entries and the command queue four. Queue overflow
  drops traffic with a diagnostic. BLE/MQTT generation counters prevent queued
  entries crossing reconnections; commands also expire after one second.

### Local-display exception

The user explicitly requested current on the Magicbit even without Wi-Fi/server.
`include/LocalStatus.h` therefore validates the 300-byte `0x02` telemetry checksum
and reads signed JK02_24S milliamperes at offset 126. This bounded snapshot includes
receipt time and BLE generation, becomes stale after ten seconds, and is cleared
on disconnect. Process it before MQTT gates. Do not turn this into a full firmware
codec; Python still validates and decodes forwarded raw bytes independently.

Before setting `bleReady`, the BLE worker sends local `0x97` then `0x96` read-only
startup requests, length field zero, using the Python command format. Validate and
consume local ACKs on a separate four-entry queue; never forward them as server
control replies. Use 1.5-second timeouts with two retries, plus a 1.5-second ACK
quiet period after each successful request, bounded to five seconds. Failure
disconnects and retries. Feed the worker watchdog throughout. Do not issue local
requests after readiness, when Python owns commands and verified controls.

`include/StatusUi.h` drives a 128×64 SSD1306 at `0x3C` (SDA 21/SCL 22) and GPIO 25
buzzer using Arduino 2.x LEDC channel APIs. The physical OLED's upper half is
damaged: render pages into a 128×32 canvas at y=32, including during slides,
and leave rows 0–31 blank. Wi-Fi, BMS, and MQTT pages each hold four
seconds then slide horizontally for 300 ms. Main-loop scheduling owns rendering
and nonblocking melodies. Connection events enqueue sounds once per transition
in a bounded 16-entry queue; initial disconnected states and MQTT events are silent.

[`include/FrameAssembler.h`](include/FrameAssembler.h) recognizes the 300-byte
`55 AA EB 90` preamble and 20-byte `AA 55 90 EB` frames, forwarding the latter only
when register byte `0xC8` identifies an ACK. Preserve split-header handling,
multiple frames per notification, leading-noise removal, new-header recovery, and
the one-second partial-frame timeout. BLE notification boundaries are not frame
boundaries. MQTT command fragments must assemble to exactly 20 bytes.

## Python protocol and control details

Use [`../backend/app/jk02.py`](../backend/app/jk02.py) as the codec source of truth
and [`../backend/app/state.py`](../backend/app/state.py) for connection and control
behavior.

- The implemented layout is explicitly **JK02_24S**. The previous backend defaults
  and eight-cell fixtures established this choice; cell count does not identify a
  wire layout. Do not add heuristic fallback to JK02_32S. Physical hardware layout
  still requires confirmation against the JK app.
- Validate the exact 300-byte length, header, record type, and additive checksum
  `sum(frame[:299]) & 0xFF == frame[299]` in Python. ACKs also require a valid
  20-byte header, length field, and sum8 checksum. This is not a polynomial CRC16.
- Python sends device-info request `0x97` and settings request `0x96` after both
  health statuses become connected, including after backend MQTT reconnection.
  Firmware forwards these server commands unchanged, after its separate local
  startup has completed.
- Switch registers are charge `0x1D`, discharge `0x1E`, and balancer `0x1F`.
  Commands contain header `AA 55 90 EB`, register, length `04`, uint32 little-endian
  value `0`/`1`, nine zero bytes, and sum8 over the first 19 bytes.
- Serialize initialization and controls: hardware ACKs have no transaction/register
  identifier. Wait 1.5 seconds for an ACK, with two retries, then up to 2.5 seconds
  for fresh evidence. Cached state or an ACK alone cannot establish success.
- Charge/discharge verification uses telemetry received after the ACK. Balancer
  enablement comes from a fresh settings read-back, independently of whether
  balancing is active. An enabled idle balancer is a valid state.
- Preserve distinct errors: `503` connection/publish failure, `409` busy/stale
  telemetry/rejection/mismatch, and `504` ACK or verification timeout. A timeout
  does not prove that the physical switch remained unchanged.
- Pack current is signed; positive is charging and negative is discharging. Compute
  signed power from voltage × current. Cell indices are one-based, cell delta is
  in mV, and the disconnected temperature sentinel `-2000` becomes `null`.

The public interfaces are `GET /api/bms/state`, `GET /api/bms/stream` (SSE),
`GET /api/bms/history`, and authenticated `POST /api/bms/switch` with
`{ "target": "charge" | "discharge" | "balancer", "state": boolean }`.
Writes require an admin session cookie and `X-CSRF-Token`; monitoring is public.
History samples fresh connected state every 20 seconds by default (15–30 configurable).
Telemetry becomes stale after ten seconds by default. Preserve nginx's disabled
SSE buffering and the browser's automatic EventSource reconnection.

## Configuration and validation

Real firmware credentials belong in ignored `include/config.h`, based on
[`include/config.h.example`](include/config.h.example). Builds without that file
fall back to example values for CI; configure real values before flashing. Backend
and broker setup is documented in the [project README](../README.md).

Run commands from the repository root, selecting checks relevant to the change:

```sh
# Framing changes: native C++ checks without a board.
sh jkbms-esp32/test-framing.sh
# Firmware changes: compile the actual magicbit target.
pio run -d jkbms-esp32
# Codec/MQTT/control changes: backend fixtures and lint.
backend/.venv/bin/python -m pytest backend/tests -q
backend/.venv/bin/ruff check backend
# API/dashboard contract changes: frontend tests and strict TypeScript build.
npm --prefix frontend test
npm --prefix frontend run build
```

If PlatformIO's global directory is read-only, select a writable cache with
`PLATFORMIO_CORE_DIR=/tmp/jkbms-platformio`; dependencies may need downloading there.
Compilation and simulated publishers do not verify BLE radio reliability or the
physical BMS firmware. For hardware validation, compare decoded readings with the
JK app, exercise BLE/broker recovery, and verify switch read-back. Update affected
tests and documentation when changing a transport or API contract.
