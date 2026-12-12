# JK BMS ESP32 firmware

This PlatformIO project turns a classic ESP32 / **magicbit** into a
BLE-to-MQTT bridge with a local OLED status display and connection sounds.
The ESP32 handles connections, binary transport, offline stream initialization,
and a minimal local current reading; Python handles the full BMS codec,
server initialization, verified controls, and history.
See the [project README](../README.md) for Docker, broker accounts, HTTP endpoints,
and dashboard setup.

## Architecture

```text
JK BMS: FFE0 service / FFE1 characteristic
    ↕ BLE notifications / writes without response
ESP32: frame assembler + bounded transport queues
    ↕ Wi-Fi / MQTT, raw binary payloads
Mosquitto → Python FastAPI → SSE / HTTP → React dashboard
```

The Arduino loop maintains Wi-Fi, initiates asynchronous MQTT connections,
publishes frames, and feeds its watchdog. A separate FreeRTOS worker scans/connects
to the BMS and writes queued commands. NimBLE notification callbacks assemble and
enqueue frames; MQTT callbacks assemble and enqueue commands. Synchronous BLE
connection attempts therefore do not block the Arduino loop.

The firmware keeps transport buffers, connection flags, generation counters,
and one current reading for its display. It validates checksums for that local
reading and local startup ACKs. Forwarded MQTT frames remain raw and unfiltered;
Python validates them independently. Firmware does not interpret switch registers
or store offline history.

## Local display and sounds

The built-in 128×64 SSD1306 OLED uses I2C address `0x3C`, SDA GPIO 21 and SCL
GPIO 22. All content uses only the bottom 32 pixels (rows 32–63), because the
upper half of this board's screen is damaged. The upper rows are cleared, and
page rendering and slides are clipped to the usable area. Screens alternate
automatically, each remaining visible for four
seconds with a 300 ms slide to the left:

- **Wi-Fi:** Connecting, Connected, or Disconnected; the connected screen also
  shows the network name (up to 21 characters) and IP address.
- **BMS:** connection status, Charging/Discharging/Idle, and current magnitude
  in amperes to two decimal places. Before telemetry arrives it shows
  “Waiting for data”; after ten seconds without valid telemetry, “Current stale”.
  Disconnecting the BMS clears the reading.
- **MQTT:** connection status (`Connected` once `jkbms/bridge/status` `online`
  is acknowledged, `Syncing...`, `Waiting Wi-Fi`, `Connecting...`, or
  `Disconnected`), broker `host:port`, and bridge client ID suffix.

The local current decoder uses the existing **JK02_24S** layout: signed
little-endian milliamperes at byte offset 126, positive for charging. It runs
before MQTT availability checks, so current remains visible without Wi-Fi,
Mosquitto, or FastAPI, including on an offline cold boot.

Before announcing BMS readiness or accepting server commands, the BLE worker
sends read-only device-info (`0x97`) and settings (`0x96`) requests with a zero
length field. Each waits up to 1.5 seconds for a valid hardware ACK with two
retries. After each successful request, a 1.5-second quiet period drains duplicate
ACKs (bounded to five seconds); initialization failure disconnects and retries.
Startup ACKs are consumed locally rather than forwarded to server controls.
Device-info contents are never decoded or logged locally. Once ready, local
requests stop and Python retains ownership of server initialization and controls.

The built-in buzzer on GPIO 25 plays two rising notes for Wi-Fi connection and
two falling notes for disconnection. BMS connection/disconnection uses three
higher-pitched rising/falling notes. Sounds play once per transition, including
the first successful connection. Initial disconnected states, failed attempts,
and MQTT transitions are silent. A bounded 16-entry queue preserves simultaneous
events; overflow drops a sound with a serial diagnostic.

Display updates, slides, and melodies use elapsed-time scheduling without blocking
delays. Missing OLED hardware logs a diagnostic and leaves transport and sounds
running. Display and sounds are enabled by default, with no button or mute control.

## Hardware and build configuration

| Setting | Configuration |
| --- | --- |
| Platform / framework | Espressif32 `6.9.0` / Arduino ESP32 `2.0.17` |
| Board / environment | `magicbit` / classic ESP32 |
| Partition table | `min_spiffs.csv` |
| Upload port | `/dev/ttyUSB0` |
| Serial monitor | `115200` baud |
| BLE client | NimBLE-Arduino `1.4.3`, one configured connection |
| MQTT client | AsyncMqttClient `0.9.0` with AsyncTCP `1.1.1` |
| Display libraries | Adafruit GFX and SSD1306 for the built-in OLED |

[`platformio.ini`](platformio.ini) is the source of truth. AsyncMqttClient was
chosen for outbound QoS 1 support. Keep the platform and transport library pins
together: NimBLE 1.x can abort during Bluetooth controller initialization with
newer Arduino frameworks, causing a reboot loop. S3/C3 builds and physical radio
behavior have not been verified.

The build applies checked compatibility fixes to the pinned MQTT/TCP sources via
[`scripts/patch_mqtt.py`](scripts/patch_mqtt.py). TCP writes retain rejected bytes
for retry; packet IDs are saved before enqueueing can destroy a packet; broker
ACKs release the output queue immediately; and only a ping response clears its
timeout. Forced TCP close aborts queued bytes so an abandoned connection cannot
later take over a replacement MQTT session. The script is idempotent and stops
the build if the expected source or library version changes.

## Configure the bridge

Use PlatformIO Core (`pio`) or its VS Code extension. From the repository root:

```sh
cp jkbms-esp32/include/config.h.example jkbms-esp32/include/config.h
```

Edit `include/config.h` before uploading:

| Define | Meaning |
| --- | --- |
| `WIFI_SSID`, `WIFI_PASSWORD` | Wi-Fi network credentials |
| `OTA_PASSWORD` | Private password for Wi-Fi firmware updates; empty or undefined disables OTA |
| `MQTT_HOST` | Home server LAN IP or hostname reachable from the ESP32 |
| `MQTT_PORT` | Broker TCP port, normally `1883` |
| `MQTT_USERNAME`, `MQTT_PASSWORD` | Broker bridge account; supplied ACL username is `bridge` |
| `BMS_MAC` | Preferred BLE MAC address; takes precedence over device name |
| `BMS_NAME` | Exact advertised name to scan for when `BMS_MAC` is empty |

The ESP32 cannot use the Docker-only hostname `mosquitto` unless your LAN also
resolves it. Use the server address reachable over Wi-Fi. Bridge MQTT credentials
are separate from the `backend` broker account and dashboard admin login.

The root `.gitignore` excludes `include/config.h`. Without that file the firmware
compiles using `config.h.example`, supporting builds without secrets. Replace the
example values before flashing. Configuration is compiled into the firmware;
rebuild and upload after changing it. There is no runtime configuration portal.

## Build, flash, and monitor

Application logs are also available over Wi-Fi on TCP port **2323**:

```sh
nc 192.168.0.240 2323
# Or use the device hostname:
nc jkbms-bridge-fc0c8225bf58.local 2323
```

Use the board's current address from the OLED or USB output. A connection replays
up to 4 KB of recent application logs, including messages recorded before Wi-Fi
connected, then streams new messages with uptime timestamps. USB output continues.
Only one viewer is accepted at a time; disconnect with Ctrl+C. This is a plain,
unauthenticated, read-only LAN service; incoming text cannot run commands.
Slow viewers cannot block monitoring and are disconnected after five seconds
without accepting pending logs. Oldest history is overwritten when the buffer
fills. Wi-Fi loss closes the viewer; reconnect after Wi-Fi returns or a reboot.
History is in RAM and is cleared by reboot. ROM boot messages, panic dumps, and
internal library logs still require USB. Live delivery pauses during OTA transfers.

All commands below run from the repository root:

```sh
# Remove previous build artifacts when changing framework versions.
pio run -d jkbms-esp32 -e magicbit -t clean
# Compile; no board is required.
pio run -d jkbms-esp32 -e magicbit
# Connect the board over USB, then upload.
pio run -d jkbms-esp32 -e magicbit -t upload
# View connection and queue diagnostics at 115200 baud.
pio device monitor -d jkbms-esp32
```

Override the device port when necessary:

```sh
pio run -d jkbms-esp32 -e magicbit -t upload --upload-port /dev/ttyUSB1
pio device monitor -d jkbms-esp32 --port /dev/ttyUSB1 --baud 115200
```

The firmware image is produced at `.pio/build/magicbit/firmware.bin` inside this
folder. If the global PlatformIO directory is read-only, select a writable cache:

```sh
PLATFORMIO_CORE_DIR=/tmp/jkbms-platformio pio run -d jkbms-esp32 -e magicbit
```

That cache may require downloading the platform, toolchain, and libraries.

## Update over Wi-Fi (OTA)

Set a private `OTA_PASSWORD` in `include/config.h`, then upload once over USB
using the `magicbit` environment. The existing `min_spiffs.csv` partition table
has two firmware slots for OTA; each image must fit in a 1,966,080-byte slot.

After Wi-Fi connects, the serial monitor prints `OTA ready` with the device's
IP address and hostname (`jkbms-bridge-<MAC>.local`). The OLED also shows its IP
on the Wi-Fi screen. From this firmware folder, use that IP for future uploads:

```sh
export OTA_HOST='192.168.0.123' # Replace with the ESP32 IP.
export OTA_PASSWORD='your-private-ota-password' # Same value as config.h.
pio run -e magicbit-ota -t upload
unset OTA_PASSWORD
```

Use `-d jkbms-esp32` as well when running from the repository root. If needed,
set `PLATFORMIO_CORE_DIR=/tmp/jkbms-platformio` as with USB builds. The OTA image
is produced in `.pio/build/magicbit-ota/firmware.bin`. The default environment
remains `magicbit` for USB uploads and normal builds.

Keep the computer and ESP32 on a trusted LAN with connectivity in both
directions: ArduinoOTA listens on UDP 3232 and connects back to the uploader's
TCP port. Password authentication does not encrypt the firmware transfer.
Close the serial monitor before uploading and leave the USB serial port closed
during the transfer; opening it can toggle the board's reset lines.
An update temporarily pauses normal loop processing and new BMS commands;
success reboots the ESP32, while failed transfers resume normal operation.
OTA starts again after Wi-Fi reconnects. Keep the configured Wi-Fi credentials
and OTA password in every future image. USB upload remains available for recovery.
Confirm the build reports Arduino 2.0.17 and the pinned library versions before
uploading. Monitor for at least five minutes: there should be no Bluetooth init
abort, watchdog warning, or reboot. Verify BLE and MQTT connect and telemetry
arrives, then temporarily disconnect the BMS and network separately to check
recovery. A successful build does not verify physical BLE operation.

## BLE framing and MQTT contract

The BLE client requires service `0xFFE0` and characteristic `0xFFE1` with
notifications and writes without response. BLE chunks are not complete messages:
the assembler accepts split headers, fragmented bodies, multiple frames in a
notification, and leading noise. It resets a partial frame after a gap exceeding
one second and resynchronizes on a new telemetry header.

| Topic | Direction relative to ESP32 | Payload | QoS | Retained |
| --- | --- | --- | --- | --- |
| `jkbms/bridge/status` | Publish | `online` / `offline` | 1 | Yes |
| `jkbms/bms/status` | Publish | `connected` / `disconnected` | 1 | Yes |
| `jkbms/bms/telemetry` | Publish | Raw 300-byte frame starting `55 AA EB 90` | 0 | No |
| `jkbms/bms/cmd` | Subscribe | Raw 20-byte command | 1 | No |
| `jkbms/bms/ack` | Publish | Raw 20-byte ACK starting `AA 55 90 EB C8` | 1 | No |

Binary payloads are forwarded without JSON, hex, or base64 encoding. The 300-byte
topic carries settings (`0x01`), cell telemetry (`0x02`), and device-info (`0x03`)
records. Python identifies their types and validates the additive sum8 checksum.
ACKs are forwarded from the BMS; accepting a local BLE write does not create one.

Firmware initializes the stream locally before announcing BMS readiness.
Python also sends startup requests `0x97` and `0x96` through the command topic
after both connections are available, including on server reconnection, to
refresh server state. FastAPI is required for the web dashboard and verified
controls, while the local display can operate offline.

The Python codec targets **JK02_24S**. This is a wire layout, not the number of
installed cells. An enabled balancer can be idle: enablement is read from settings,
while activity comes from telemetry. Python verifies charge/discharge writes using
fresh telemetry and balancer writes using a fresh settings read-back.

## Recovery and buffering

- BLE connection timeout is five seconds. Failed attempts back off from one to
  thirty seconds; exact-name discovery scans for three seconds when no MAC is set.
- A ready BLE connection with no valid cell readings for thirty seconds is
  disconnected and initialized again, including when MQTT is unavailable. Each
  connection gets a thirty-second grace period after initialization. The UI still
  marks readings stale after ten seconds. Recovery logs `BMS telemetry stalled`;
  rejected MQTT frame publishes log `MQTT frame publish failed` with heap usage.
- Serial logs include Wi-Fi disconnect reason codes and a health summary every
  ten seconds with uptime, Wi-Fi signal, MQTT/BLE state, local telemetry age, and
  free heap. Capture these during an outage to distinguish Wi-Fi loss, MQTT loss,
  reboots, and a stalled BMS stream. An age of `4294967295` means no valid reading.
- Wi-Fi reconnect attempts run every ten seconds while disconnected. MQTT attempts
  use independent exponential backoff capped at thirty seconds; a connection
  attempt exceeding ten seconds is abandoned.
- Wi-Fi uses minimum modem sleep (`WIFI_PS_MIN_MODEM`), required for Wi-Fi/BLE
  coexistence on the pinned ESP-IDF 4.4 framework. Disabling it can abort inside
  `coex_core_enable` during BLE initialization. Keep it enabled on reconnects.
  A 15-second hardware task watchdog is fed by the Arduino loop and BLE worker.
- MQTT uses a chip-specific `jkbms-bridge-…` client ID, clean sessions, and a
  twenty-second keepalive. Retained `offline` is its Last Will. Both connection
  statuses are republished on reconnect, and command subscriptions are restored.
  The broker must acknowledge the command subscription before health is published.
  Current BLE state is published before bridge `online`, preventing initialization
  against a retained state from a previous boot. Old queued status/ACK packets are
  cleared on disconnect.
- The frame queue has eight entries and the command queue four. Commands expire
  after one second; retained MQTT commands and payloads other than 20 bytes are
  rejected. Generation counters prevent queued traffic crossing reconnections.
  Overflow drops entries with a serial diagnostic; nothing is stored for offline replay.

## First run and troubleshooting

Start the Docker stack, upload configured firmware, and open the serial monitor.
Look for `MQTT connected` and `BMS BLE connected`; either can appear first. The
dashboard should then show both connections and fresh readings. Check API state
with `GET /api/bms/state` and backend logs with `docker compose logs -f api mosquitto`.

| Symptom | Checks |
| --- | --- |
| `pio` not found | Install/configure PlatformIO Core or use the PlatformIO VS Code terminal. |
| Upload cannot open the port | Check the actual USB device path, cable, permissions, and whether another serial monitor holds the port. |
| Startup abort in `coex_core_enable` | Keep Wi-Fi modem sleep enabled before BLE initialization and on reconnects; do not use `WiFi.setSleep(false)` or `WIFI_PS_NONE` with the pinned framework. |
| No `MQTT connected` message | Check Wi-Fi credentials, server LAN address, TCP 1883 reachability, broker credentials, and broker logs. |
| MQTT connects but BLE does not | Check MAC/name, range, and that FFE0/FFE1 provide the required properties; disconnect another BMS client and retry if one is connected. |
| Both connect, but no telemetry | Check FastAPI is running and subscribed, ACL permissions, and backend initialization/checksum errors. |
| Dashboard readings are stale | Check both connection states and telemetry age; a retained BLE status alone is not proof of current availability. |
| Queue-full diagnostics | Check broker availability and whether notification/command traffic exceeds the bounded queues; dropped writes produce no synthetic ACK. |
| Repeated watchdog resets | Inspect serial output around each reset for blocked radio operations and check power stability; preserve watchdog supervision while investigating. |

Compare pack voltage, signed current, cell voltages, SOC, and temperatures against
the JK app to confirm the physical BMS layout before commissioning controls. Test
BLE and broker interruption/recovery, then verify each switch under appropriate
operating conditions. A timed-out control may still have changed the physical
switch; inspect fresh read-back before retrying.

## Tests and source map

```sh
sh jkbms-esp32/test-framing.sh
# After pio run has installed the pinned transport libraries:
python3 jkbms-esp32/test-mqtt.py
# Local socket integration checks (requires free localhost port 2323):
python3 jkbms-esp32/test-wifi-logging.py
```

The native tests need a C++ compiler and cover every telemetry/ACK split point,
concatenated frames, leading noise, partial-frame timeout, and truncated-frame
recovery, plus local current decoding/checksums, startup request fixtures and
ACK quarantine/retries, stale readings, carousel and melody timing, and timer
rollover. Run `pio run` as well after firmware changes. These checks do not prove
physical BLE reliability or control behavior on a particular BMS firmware.

Log tests cover history replay, buffer eviction, short and rejected writes,
read-only input, slow viewers, USB mirroring, and viewer/Wi-Fi reconnects.

The MQTT test compiles the actual library queue/close methods against a controlled
TCP sink, with address and undefined-behavior sanitizers. It covers rejected and
partial TCP writes, packet lifetime, immediate queue release after broker ACKs,
ping timeout preservation, and aborting abandoned TCP sessions. No board or
running broker is required.

For hardware acceptance, cold-boot without Wi-Fi or the server and compare OLED
current against the JK app. Check the four-second screen hold and slide, all four
connection sounds, stale data behavior, and disconnect/reconnect clearing. Restore
Wi-Fi/server access and verify raw MQTT telemetry and server switch read-back.

- [`src/main.cpp`](src/main.cpp): connection handling, watchdog, callbacks, and queues.
- [`include/FrameAssembler.h`](include/FrameAssembler.h): transport-only frame assembly.
- [`include/LocalStatus.h`](include/LocalStatus.h): minimal current codec, local startup and UI timing.
- [`include/StatusUi.h`](include/StatusUi.h): OLED rendering and buzzer output.
- [`src/BridgeLog.cpp`](src/BridgeLog.cpp): USB log mirroring and nonblocking Wi-Fi log service.
- [`include/LogBuffer.h`](include/LogBuffer.h): bounded log history and viewer cursors.
- [`test/framing.cpp`](test/framing.cpp): native framing checks.
- [`../backend/app/jk02.py`](../backend/app/jk02.py): binary codec and command generation.
- [`../backend/app/state.py`](../backend/app/state.py): cache, initialization, verified controls.
- [`SKILL.md`](SKILL.md): architecture and maintenance guidance for agents.

`Refactor.md` preserves the original request. This README and the root README
describe the resolved implementation choices, including classic ESP32 targeting,
AsyncMqttClient and settings-frame forwarding. Local display/current initialization
is the documented exception to the original transport-only firmware architecture.
