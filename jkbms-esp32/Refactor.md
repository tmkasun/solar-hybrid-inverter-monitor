# Refactor Project: JK BMS BLE-to-MQTT Monitor & Controller (Remove Inverter & Raspberry Pi Dependencies)

Inspect the current repository structure first, then refactor this project from a Raspberry Pi hybrid-inverter monitor into a **JK BMS BLE-to-MQTT monitoring and control system** powered by an **ESP32 stateless bridge**, **Dockerized Eclipse Mosquitto + Python FastAPI backend**, and the existing **React/TypeScript frontend**.

## 1. Scope & Removals
- **Remove all hybrid inverter logic:** Delete or replace all Voltronic/Axpert PI30 serial communication (`QPIGS`, `QMOD`, CRC16 serial polling, RS232/USB serial drivers, and inverter-specific UI widgets/models). The new inverter has its own DTU and must not be part of this codebase.
- **Replace Raspberry Pi host assumptions:** The ESP32 connects to the JK BMS over BLE and communicates with the home server over Wi-Fi using MQTT. All backend services run in Docker on the home server.

---

## 2. Architecture & MQTT Contract
Implement a strict separation of concerns where the **ESP32 is a stateless binary byte forwarder** and **Python handles all protocol decoding, CRC checks, state caching, and database writes**.

### MQTT Topics & QoS
| Topic | Direction | Payload | QoS | Retained | Notes |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `jkbms/bridge/status` | ESP32 -> Server | `"online"` / `"offline"` | `1` | `true` | Configure `"offline"` as MQTT Last Will and Testament (LWT). |
| `jkbms/bms/status` | ESP32 -> Server | `"connected"` / `"disconnected"` | `1` | `true` | Reflects active BLE connection state to the JK BMS. |
| `jkbms/bms/telemetry` | ESP32 -> Server | Raw 300-byte binary frame | `0` | `false` | Complete reassembled JK02 BLE notification frame (~1 Hz). |
| `jkbms/bms/cmd` | Server -> ESP32 | Raw 20-byte binary command | `1` | `false` | Control frame sent from Python to write to BMS BLE. |
| `jkbms/bms/ack` | ESP32 -> Server | Raw 20-byte `0xC8` ACK frame | `1` | `false` | Hardware ACK notification emitted by BMS after a write. |

---

## Hardware & PlatformIO Target Override (`magicbit` / Classic ESP32)
Use the following exact `platformio.ini` configuration for the firmware project in `/jkbms-esp32`:

```ini
[env:magicbit]
platform = espressif32
board = magicbit
framework = arduino
upload_port = /dev/ttyUSB0
monitor_speed = 115200
board_build.partitions = min_spiffs.csv
build_flags =
    -D MQTT_MAX_PACKET_SIZE=512
    -D CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1
lib_deps =
    h2zero/NimBLE-Arduino@^1.4.2
    knolleary/PubSubClient@^2.8
    adafruit/Adafruit GFX Library
    adafruit/Adafruit SSD1306

## 3. Deliverables to Implement

### A. ESP32 Firmware (`/jkbms-esp32` — PlatformIO / Arduino C++ for ESP32-S3 / ESP32-C3)
- Use **`NimBLE-Arduino`** and **`PubSubClient`** (or `AsyncMqttClient`), targeting dual-core ESP32-S3 / ESP32-C3.
- Call `esp_wifi_set_ps(WIFI_PS_NONE)` after Wi-Fi init to prevent radio modem-sleep latency spikes and BLE packet drops.
- Enable the ESP32 hardware task watchdog timer (15s timeout) fed in the main loop for automatic recovery from radio hangs.
- **BLE Client (`Service: 0xFFE0`, `Characteristic: 0xFFE1`):**
  - Connect to the configured JK BMS MAC address / device name with non-blocking exponential backoff reconnects while keeping Wi-Fi/MQTT alive.
  - Subscribe to notifications on `0xFFE1`:
    - Reassemble fragmented ~20-byte chunks starting with header `0x55 0xAA 0xEB 0x90` into a **300-byte telemetry frame**. Once 300 bytes are received and the 1-byte checksum (`sum(bytes[0..298]) & 0xFF`) is valid, publish the raw 300 bytes to `jkbms/bms/telemetry` (QoS 0).
    - Detect 20-byte command acknowledgement frames starting with `0xAA 0x55 0x90 0xEB 0xC8` and publish the raw 20 bytes to `jkbms/bms/ack` (QoS 1).
  - Subscribe to `jkbms/bms/cmd` (QoS 1) and write incoming 20-byte payloads directly to BLE characteristic `0xFFE1` (write without response).
- Provide a clean `config.h.example` for Wi-Fi, MQTT broker credentials, and target JK BMS MAC/name.

### B. Docker Compose Infrastructure (`docker-compose.yml`)
- Configure **Eclipse Mosquitto** (`eclipse-mosquitto:2`) alongside the Python FastAPI backend container on an internal bridge network (exposing `1883` to the LAN for the ESP32).
- Include persistent volumes for Mosquitto config/data and the database.

### C. Python FastAPI Backend (`/backend`)
1. **Async MQTT Client (`aiomqtt`):**
   - Run inside FastAPI's `lifespan` context manager with automatic reconnect handling.
   - Track `bridge_online` (`jkbms/bridge/status`) and `bms_connected` (`jkbms/bms/status`).
2. **JK BMS Binary Protocol Codec (`jk02` format):**
   - **Telemetry Decoder (`300 bytes`):** Validate header (`0x55 0xAA 0xEB 0x90`) and checksum (`sum(frame[:299]) & 0xFF`). Decode:
     - Individual cell voltages (mV / V), cell count, min cell voltage/index, max cell voltage/index, and cell voltage delta (mV).
     - Pack voltage (V), pack current (A, signed), pack power (W), State of Charge (SOC %), remaining capacity (Ah), nominal capacity (Ah), cycle count, and cycle capacity.
     - Temperature sensors (MOSFET temp, Battery T1, Battery T2).
     - MOSFET & balancer boolean states (`charge_enabled`, `discharge_enabled`, `balancer_enabled`, `balancing_active`) and active alarm/protection bitmask flags.
   - **Command Builder (`20 bytes`):**
     - Format: `[0xAA, 0x55, 0x90, 0xEB, register, 0x04, <4-byte little-endian uint32 value>, <9 zero bytes>, checksum]` where `checksum = sum(frame[:19]) & 0xFF`.
     - Supported registers: `0x1D` (Charge MOSFET), `0x1E` (Discharge MOSFET), `0x1F` (Active Balancer). Value `1` = ON, `0` = OFF.
3. **In-Memory State Cache & Live SSE Stream:**
   - Store the latest decoded BMS state + connection statuses in an in-memory state manager.
   - Expose `GET /api/bms/state` (latest snapshot) and `GET /api/bms/stream` (**Server-Sent Events / SSE**) pushing JSON updates immediately whenever a new telemetry or status message arrives.
4. **Two-Stage Verified Control Endpoint (`POST /api/bms/switch`):**
   - Request body: `{ "target": "charge" | "discharge" | "balancer", "state": true | false }`.
   - **Stage 1:** Publish the 20-byte command to `jkbms/bms/cmd` (QoS 1) and await a `0xC8` frame on `jkbms/bms/ack` (timeout ~1.5s, up to 2 retries).
   - **Stage 2:** Wait for the next telemetry frame(s) (up to ~2.5s) to verify the target MOSFET/balancer state bit actually reflects the requested state before returning `200 OK` (return `504` / `409` with clear error details if unconfirmed).
5. **Downsampled Historical Persistence:**
   - Run a background async task every **15–30 seconds** that reads the in-memory state (when `bms_connected` is true) and writes a single historical record to the database (indexing timestamp, pack voltage, pack current, pack power, SOC, min/max cell voltage, cell delta, temperatures, and switch states).
   - Expose `GET /api/bms/history` with time-range query parameters (`1h`, `6h`, `24h`, `7d`, `30d`, or custom `start`/`end`) returning downsampled series for charting.

### D. React / TypeScript Frontend (`/frontend`)
- Update existing types, API client, and UI components to consume `GET /api/bms/stream` (via `EventSource` with auto-reconnect) and `GET /api/bms/history`.
- **Dashboard Views:**
  - Connection health badges for **ESP32 Bridge** (`online`/`offline`) and **JK BMS BLE** (`connected`/`disconnected`), plus active alarm/protection warnings.
  - Primary KPI cards: Pack Voltage, Pack Current, Power (W), SOC (%), Remaining Capacity (Ah), Cycle Count, Temperatures (MOS / T1 / T2), and Cell Delta (mV).
  - **Individual Cell Voltages bar/grid visualization** highlighting the highest cell, lowest cell, and active balancing status.
  - **Control Panel** with toggle switches for **Charge MOSFET**, **Discharge MOSFET**, and **Active Balancer** (with confirmation prompt for disabling Discharge/Charge, pending spinner during two-stage verification, and toast feedback on success/failure).
  - Historical trend charts (SOC, Pack Voltage/Current, Min/Max Cell Voltage & Delta) backed by `/api/bms/history`.

---

## Execution Instructions
1. First, inspect the existing repository files and summarize what will be removed, reused, or replaced.
2. Update `docker-compose.yml` and backend dependencies (`pyproject.toml` / `requirements.txt`).
3. Implement the ESP32 firmware in `/jkbms-esp32` with clear build/flash instructions.
4. Implement the Python FastAPI MQTT service, JK BMS codec, SSE stream, verified switch API, and historical database persistence.
5. Update the React/TypeScript frontend to match the new API and verify there are no broken imports, unused inverter references, or TypeScript/Python lint errors.