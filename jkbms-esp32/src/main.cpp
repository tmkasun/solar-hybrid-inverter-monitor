#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <AsyncMqttClient.h>
#include <NimBLEDevice.h>
#include <esp_wifi.h>
#include <esp_err.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>
#include <atomic>
#include "BridgeLog.h"
#include "FrameAssembler.h"
#include "LocalStatus.h"
#include "StatusUi.h"
#if __has_include("config.h")
#include "config.h"
#else
// Builds without secrets are permitted for CI; configure before flashing.
#include "config.h.example"
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif

namespace {
AsyncMqttClient mqtt;
NimBLEClient* client = nullptr;
NimBLERemoteCharacteristic* characteristic = nullptr;
FrameAssembler assembler;
std::atomic<bool> bleReady{false}, bridgeStatusDirty{false}, bmsStatusDirty{false}, cmdSubDirty{false};
std::atomic<bool> mqttReady{false}, mqttConnecting{false}, bridgeOnlineAcked{false};
std::atomic<bool> commandSubscribed{false}, subscriptionRejected{false};
std::atomic<uint32_t> bleEpoch{0}, mqttEpoch{0};
QueueHandle_t frames, commands, startupAcks, sounds;
StatusUi statusUi;
std::atomic<bool> wifiReady{false}, wifiEverConnected{false};
uint32_t wifiRetryAt = 0;
portMUX_TYPE currentMux = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE mqttMux = portMUX_INITIALIZER_UNLOCKED;
uint16_t bridgeStatusPubId = 0, earlyPubAckId = 0;
LocalStatus::Current currentReading;
struct Frame { uint32_t bleGeneration, mqttGeneration; uint16_t length; uint8_t bytes[300]; };
struct Command { uint32_t bleGeneration, mqttGeneration, at; uint8_t bytes[20]; };
char mqttId[40];
std::atomic<bool> otaUpdating{false};

void setupOta() {
  if (!OTA_PASSWORD[0]) {
    bridgeLog.println("OTA disabled: configure OTA_PASSWORD");
    return;
  }
  ArduinoOTA.setHostname(mqttId);
  ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() {
    otaUpdating = true;
    // ArduinoOTA.handle() blocks during transfer, including network waits.
    // Keep the BLE worker watched while temporarily unwatching this task.
    ESP_ERROR_CHECK(esp_task_wdt_delete(nullptr));
    bridgeLog.println("OTA update started");
  });
  ArduinoOTA.onEnd([]() { bridgeLog.println("OTA complete; rebooting"); });
  ArduinoOTA.onError([](ota_error_t error) {
    bridgeLog.printf("OTA error: %u\n", static_cast<unsigned>(error));
  });
}

void handleOta() {
  if (!OTA_PASSWORD[0]) return;
  static bool started = false;
  if (!wifiReady) {
    if (started) ArduinoOTA.end();
    started = false;
    return;
  }
  if (!started) {
    ArduinoOTA.begin();
    started = true;
    bridgeLog.printf("OTA ready: %s.local (%s), port 3232\n", mqttId,
                  WiFi.localIP().toString().c_str());
  }
  ArduinoOTA.handle();
  // A successful upload reboots inside handle(); failures resume normal work.
  if (otaUpdating.exchange(false)) ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
}

void connectionSound(LocalStatus::Sound sound) {
  if (xQueueSend(sounds, &sound, 0) != pdTRUE) bridgeLog.println("Sound queue full; dropping sound");
}

void notification(NimBLERemoteCharacteristic*, uint8_t* data, size_t length, bool) {
  assembler.feed(data, length, millis(), [](const uint8_t* bytes, size_t size) {
    int32_t milliamps;
    if (LocalStatus::decodeCurrent(bytes, size, milliamps)) {
      portENTER_CRITICAL(&currentMux);
      currentReading.milliamps = milliamps;
      currentReading.at = millis();
      currentReading.generation = bleEpoch.load();
      currentReading.valid = true;
      portEXIT_CRITICAL(&currentMux);
    }
    // Startup runs before readiness. Its ACKs must never reach server controls.
    if (size == 20 && !bleReady) {
      bool accepted;
      if (LocalStatus::decodeAck(bytes, size, accepted)
          && xQueueSend(startupAcks, &accepted, 0) != pdTRUE) bridgeLog.println("Startup ACK queue full; dropping ACK");
      return;
    }
    if (!mqttReady || !bleReady) return; // Never replay frames after an outage.
    Frame frame{};
    frame.bleGeneration = bleEpoch;
    frame.mqttGeneration = mqttEpoch;
    frame.length = size;
    memcpy(frame.bytes, bytes, size);
    if (xQueueSend(frames, &frame, 0) != pdTRUE) bridgeLog.println("Frame queue full; dropping frame");
  });
}

class Callbacks : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient*) override {
    portENTER_CRITICAL(&currentMux);
    const bool wasReady = bleReady.exchange(false);
    ++bleEpoch;
    currentReading.valid = false;
    portEXIT_CRITICAL(&currentMux);
    bridgeLog.println("BMS BLE disconnected");
    if (wasReady) connectionSound(LocalStatus::Sound::BmsDown);
    bmsStatusDirty = true;
  }
} callbacks;

bool initializeBms() {
  // Local reads are confined to this pre-ready phase. Python still owns all
  // switch operations and read-back verification once the bridge is ready.
  LocalStatus::Startup startup;
  while (client->isConnected()) {
    esp_task_wdt_reset();
    bool accepted;
    while (xQueueReceive(startupAcks, &accepted, 0) == pdTRUE) {
      bridgeLog.printf("BMS startup ACK: %s", accepted ? "accepted" : "rejected");
      startup.acknowledge(accepted, millis());
    }
    const auto action = startup.tick(millis());
    if (action == LocalStatus::Startup::Action::Ready) return true;
    if (action == LocalStatus::Startup::Action::Failed) return false;
    if (action == LocalStatus::Startup::Action::DeviceInfo || action == LocalStatus::Startup::Action::Settings) {
      uint8_t request[20];
      LocalStatus::startupRequest(action == LocalStatus::Startup::Action::DeviceInfo ? 0x97 : 0x96, request);
      bridgeLog.printf("BMS startup read: 0x%02X", static_cast<unsigned>(request[4]));
      if (!characteristic->writeValue(request, sizeof(request), false)) return false;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  return false;
}

bool connectBms() {
  NimBLEAddress address(BMS_MAC[0] ? BMS_MAC : "00:00:00:00:00:00");
  if (!BMS_MAC[0]) {
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->setActiveScan(true);
    NimBLEScanResults results = scan->start(3, false);
    bool found = false;
    for (int i = 0; i < results.getCount(); ++i) {
      auto device = results.getDevice(i);
      if (device.getName() == BMS_NAME) {
        address = device.getAddress(); found = true; break;
      }
    }
    scan->clearResults();
    if (!found) {
      bridgeLog.println("BMS not found during BLE scan");
      return false;
    }
  }
  bridgeLog.println("BMS BLE connecting");
  if (!client->connect(address, true)) {
    bridgeLog.printf("BMS BLE connect failed: error=%d", client->getLastError());
    return false;
  }
  auto service = client->getService(NimBLEUUID(static_cast<uint16_t>(0xFFE0)));
  characteristic = service ? service->getCharacteristic(NimBLEUUID(static_cast<uint16_t>(0xFFE1))) : nullptr;
  if (!characteristic || !characteristic->canNotify() || !characteristic->canWriteNoResponse()) {
    bridgeLog.println("BMS BLE missing required FFE0/FFE1 properties");
    client->disconnect(); return false;
  }
  assembler.reset();
  const uint32_t generation = ++bleEpoch;
  xQueueReset(startupAcks);
  if (!characteristic->subscribe(true, notification)) {
    bridgeLog.println("BMS BLE notification subscription failed");
    client->disconnect();
    return false;
  }
  if (!initializeBms()) {
    bridgeLog.println("BMS local initialization failed; reconnecting");
    client->disconnect();
    return false;
  }
  // Disconnect and readiness changes share the snapshot lock so a disconnect
  // during startup completion cannot leave a stale true readiness flag.
  portENTER_CRITICAL(&currentMux);
  const bool stillConnected = bleEpoch.load() == generation;
  if (stillConnected) bleReady = true;
  portEXIT_CRITICAL(&currentMux);
  if (!stillConnected) return false;
  connectionSound(LocalStatus::Sound::BmsUp);
  bmsStatusDirty = true;
  bridgeLog.println("BMS BLE connected");
  return true;
}

void bleWorker(void*) {
  ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
  client = NimBLEDevice::createClient();
  client->setClientCallbacks(&callbacks, false);
  client->setConnectTimeout(5);
  uint32_t retryAt = 0, backoff = 1000, readyAt = 0;
  bool recovering = false;
  for (;;) {
    esp_task_wdt_reset();
    if (otaUpdating) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    if (recovering) {
      // disconnect() is asynchronous; wait for the callback to invalidate the
      // old session before reconnecting or accepting any further commands.
      if (bleReady) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      recovering = false;
    }
    if (!bleReady && static_cast<int32_t>(millis() - retryAt) >= 0) {
      if (connectBms()) { backoff = 1000; readyAt = millis(); }
      else {
        retryAt = millis() + backoff;
        backoff = min(backoff * 2, uint32_t(30000));
      }
    }
    if (bleReady) {
      LocalStatus::Current current;
      uint32_t generation;
      portENTER_CRITICAL(&currentMux);
      current = currentReading;
      generation = bleEpoch.load();
      portEXIT_CRITICAL(&currentMux);
      if (current.stalled(millis(), generation, readyAt)) {
        bridgeLog.println("BMS telemetry stalled for 30s; reconnecting BLE");
        recovering = client->disconnect() == 0;
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
    }
    Command command{};
    while (xQueueReceive(commands, &command, 0) == pdTRUE) {
      if (bleReady && mqttReady && command.bleGeneration == bleEpoch
          && command.mqttGeneration == mqttEpoch && millis() - command.at < 1000) {
        // Server commands remain raw; only Python interprets switch registers.
        if (!characteristic->writeValue(command.bytes, sizeof(command.bytes), false)) {
          bridgeLog.println("BMS command BLE write failed");
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
} // namespace

void setup() {
  Serial.begin(115200);
#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t config = {15000, (1 << portNUM_PROCESSORS) - 1, true};
  esp_err_t watchdogResult = esp_task_wdt_init(&config);
  if (watchdogResult == ESP_ERR_INVALID_STATE) watchdogResult = esp_task_wdt_reconfigure(&config);
  ESP_ERROR_CHECK(watchdogResult);
#else
  ESP_ERROR_CHECK(esp_task_wdt_init(15, true));
#endif
  ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
  frames = xQueueCreate(8, sizeof(Frame));
  commands = xQueueCreate(4, sizeof(Command));
  startupAcks = xQueueCreate(4, sizeof(bool));
  sounds = xQueueCreate(16, sizeof(LocalStatus::Sound));
  configASSERT(frames && commands && startupAcks && sounds);
  statusUi.begin();
  snprintf(mqttId, sizeof(mqttId), "jkbms-bridge-%012llx", ESP.getEfuseMac());
  setupOta();
  mqtt.setClientId(mqttId);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCredentials(MQTT_USERNAME, MQTT_PASSWORD);
  mqtt.setCleanSession(true);
  mqtt.setKeepAlive(20);
  mqtt.setWill("jkbms/bridge/status", 1, true, "offline");
  mqtt.onConnect([](bool) {
    portENTER_CRITICAL(&mqttMux);
    bridgeStatusPubId = 0;
    earlyPubAckId = 0;
    portEXIT_CRITICAL(&mqttMux);
    bridgeOnlineAcked = false;
    commandSubscribed = false;
    subscriptionRejected = false;
    bridgeStatusDirty = true;
    bmsStatusDirty = true;
    cmdSubDirty = true;
    ++mqttEpoch;
    mqttConnecting = false;
    mqttReady = true;
    bridgeLog.println("MQTT connected");
  });
  mqtt.onDisconnect([](AsyncMqttClientDisconnectReason reason) {
    mqttReady = false;
    mqttConnecting = false;
    bridgeOnlineAcked = false;
    commandSubscribed = false;
    // AsyncMqttClient retains QoS 1 packets until the next CONNACK even with
    // clean sessions. Drop old status/ACK packets before starting another one.
    mqtt.clearQueue();
    portENTER_CRITICAL(&mqttMux);
    bridgeStatusPubId = 0;
    earlyPubAckId = 0;
    portEXIT_CRITICAL(&mqttMux);
    ++mqttEpoch;
    bridgeLog.printf("MQTT disconnected: %d\n", static_cast<int>(reason));
  });
  mqtt.onSubscribe([](uint16_t, uint8_t qos) {
    if (!mqttReady) return;
    if (qos <= 1) {
      commandSubscribed = true;
      bridgeLog.println("MQTT command subscription acknowledged");
    } else {
      subscriptionRejected = true;
      bridgeLog.println("MQTT command subscription rejected");
    }
  });
  mqtt.onPublish([](uint16_t packetId) {
    bool ackedOnline = false;
    portENTER_CRITICAL(&mqttMux);
    if (bridgeStatusPubId == packetId) {
      bridgeStatusPubId = 0;
      bridgeOnlineAcked = true;
      ackedOnline = true;
    } else if (!bridgeOnlineAcked && bridgeStatusPubId == 0) {
      earlyPubAckId = packetId;
    }
    portEXIT_CRITICAL(&mqttMux);
    if (ackedOnline) bridgeLog.println("MQTT bridge online acknowledged");
  });
  mqtt.onMessage([](char* topic, char* payload, AsyncMqttClientMessageProperties properties,
                    size_t length, size_t index, size_t total) {
    static Command command{};
    static size_t received = 0;
    if (strcmp(topic, "jkbms/bms/cmd") || properties.retain || total != 20 || !bleReady || !mqttReady || otaUpdating) return;
    if (index == 0) {
      command = Command{};
      command.bleGeneration = bleEpoch;
      command.mqttGeneration = mqttEpoch;
      command.at = millis(); received = 0;
    }
    if (index != received || index + length > 20) { received = 0; return; }
    memcpy(command.bytes + index, payload, length);
    received += length;
    if (received == 20) {
      if (xQueueSend(commands, &command, 0) != pdTRUE) bridgeLog.println("Command queue full; dropping command");
      received = 0;
    }
  });
  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      const uint8_t reason = info.wifi_sta_disconnected.reason;
      bridgeLog.printf("Wi-Fi disconnected: reason=%u%s\n", static_cast<unsigned>(reason),
                      reason == WIFI_REASON_AUTH_EXPIRE ? " (authentication expired)"
                      : reason == WIFI_REASON_ASSOC_LEAVE ? " (station left AP)" : "");
    } else if (event == ARDUINO_EVENT_WIFI_STA_LOST_IP) {
      bridgeLog.println("Wi-Fi IP address lost");
    }
  });
  WiFi.mode(WIFI_STA);
  // ESP-IDF 4.4 requires modem sleep for Wi-Fi/BLE coexistence.
  // Set Arduino's saved policy too, so reconnects keep the same mode.
  WiFi.setSleep(true);
  WiFi.setAutoReconnect(true);
  // Let begin() finish its initial scan/authentication/DHCP before fallback.
  wifiRetryAt = millis() + 10000;
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));
  bridgeLog.println("Initializing BLE (Wi-Fi modem sleep enabled)");
  NimBLEDevice::init("");
  bridgeLog.println("BLE initialized");
  xTaskCreate(bleWorker, "bms-ble", 8192, nullptr, 1, nullptr);
}

void loop() {
  esp_task_wdt_reset();
  // IP events can be queued across a disconnect. Check the current association
  // and IP together rather than announcing readiness from an old GOT_IP event.
  wifi_ap_record_t accessPoint{};
  const bool associated = esp_wifi_sta_get_ap_info(&accessPoint) == ESP_OK;
  const IPAddress localIp = WiFi.localIP();
  const bool networkReady = associated && WiFi.status() == WL_CONNECTED && uint32_t(localIp) != 0;
  const bool wasWifiReady = wifiReady.exchange(networkReady);
  if (networkReady && !wasWifiReady) {
    wifiEverConnected = true;
    connectionSound(LocalStatus::Sound::WifiUp);
    bridgeLog.printf("Wi-Fi connected: IP=%s RSSI=%d dBm channel=%u\n",
                    localIp.toString().c_str(), static_cast<int>(accessPoint.rssi),
                    static_cast<unsigned>(accessPoint.primary));
  } else if (!networkReady && wasWifiReady) {
    connectionSound(LocalStatus::Sound::WifiDown);
  }
  bridgeLog.tick(millis(), wifiReady.load());
  handleOta();
  LocalStatus::Current current;
  portENTER_CRITICAL(&currentMux);
  current = currentReading;
  portEXIT_CRITICAL(&currentMux);
  const StatusUi::MqttInfo mqttInfo{mqttReady.load(), mqttConnecting.load(),
                                    bridgeOnlineAcked.load(), MQTT_HOST, MQTT_PORT, mqttId};
  statusUi.tick(millis(), sounds, wifiReady, wifiEverConnected, bleReady, current, bleEpoch, mqttInfo);
  static uint32_t diagnosticAt = 0;
  if (uint32_t(millis() - diagnosticAt) >= 10000) {
    diagnosticAt = millis();
    bridgeLog.printf("Health: uptime=%lu wifi=%d rssi=%d mqtt=%d onlineAck=%d ble=%d telemetryAgeMs=%lu free=%u maxAlloc=%u\n",
                  static_cast<unsigned long>(diagnosticAt), int(wifiReady.load()), WiFi.RSSI(),
                  int(mqttReady.load()), int(bridgeOnlineAcked.load()), int(bleReady.load()),
                  static_cast<unsigned long>(current.valid ? uint32_t(diagnosticAt - current.at) : UINT32_MAX),
                  ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  }
  static uint32_t mqttRetry = 0, mqttBackoff = 1000, connectingAt = 0, healthThrottleAt = 0;
  static bool healthThrottle = false;
  if (!networkReady) {
    if (mqttReady || mqttConnecting) {
      mqtt.disconnect(true);
      mqttReady = false;
      mqttConnecting = false;
      mqttRetry = millis() + mqttBackoff;
    }
    if (!associated && static_cast<int32_t>(millis() - wifiRetryAt) >= 0) {
      // reconnect() forcibly disconnects, interrupting authentication and DHCP.
      // A direct connect request leaves the current attempt intact if busy.
      const esp_err_t result = esp_wifi_connect();
      bridgeLog.printf("Wi-Fi fallback connect: %s\n", esp_err_to_name(result));
      wifiRetryAt = millis() + 10000;
    }
  } else if (!mqttReady && !mqttConnecting && static_cast<int32_t>(millis() - mqttRetry) >= 0) {
    mqttConnecting = true; connectingAt = millis();
    bridgeLog.println("MQTT connecting");
    mqtt.connect();
    mqttRetry = millis() + mqttBackoff;
    mqttBackoff = min(mqttBackoff * 2, uint32_t(30000));
  }
  if (mqttConnecting && millis() - connectingAt > 10000) {
    bridgeLog.println("MQTT connection attempt timed out");
    mqtt.disconnect(true);
    mqttConnecting = false;
    mqttRetry = millis() + mqttBackoff;
    mqttBackoff = min(mqttBackoff * 2, uint32_t(30000));
  }
  if (subscriptionRejected.exchange(false)) {
    mqtt.disconnect(true);
    mqttRetry = millis() + mqttBackoff;
    mqttBackoff = min(mqttBackoff * 2, uint32_t(30000));
  }
  if (!mqttReady) {
    healthThrottle = false;
  } else {
    mqttBackoff = 1000;
    if (healthThrottle && uint32_t(millis() - healthThrottleAt) >= 1000U) {
      healthThrottle = false;
    }
    if (!healthThrottle) {
      if (cmdSubDirty.exchange(false)) {
        if (mqtt.subscribe("jkbms/bms/cmd", 1) == 0) {
          cmdSubDirty = true;
          healthThrottle = true;
          healthThrottleAt = millis();
          bridgeLog.println("MQTT command subscribe deferred");
        }
      }
      // Publish current BLE state before online; retained connected state may
      // belong to the previous boot. The server can bootstrap on online.
      if (!healthThrottle && commandSubscribed && bmsStatusDirty.exchange(false)) {
        const bool bmsConnected = bleReady.load();
        if (mqtt.publish("jkbms/bms/status", 1, true, bmsConnected ? "connected" : "disconnected") == 0) {
          bmsStatusDirty = true;
          healthThrottle = true;
          healthThrottleAt = millis();
          bridgeLog.printf("MQTT BMS status publish deferred (free=%u, maxAlloc=%u)\n",
                        ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        }
      }
      if (!healthThrottle && commandSubscribed && bridgeStatusDirty.exchange(false)) {
        const uint16_t id = mqtt.publish("jkbms/bridge/status", 1, true, "online");
        if (id != 0) {
          bool ackedEarly = false;
          portENTER_CRITICAL(&mqttMux);
          if (earlyPubAckId == id) {
            bridgeOnlineAcked = true;
            earlyPubAckId = 0;
            ackedEarly = true;
          } else {
            bridgeStatusPubId = id;
          }
          portEXIT_CRITICAL(&mqttMux);
          if (ackedEarly) bridgeLog.println("MQTT bridge online acknowledged");
        } else {
          bridgeStatusDirty = true;
          healthThrottle = true;
          healthThrottleAt = millis();
          bridgeLog.printf("MQTT bridge status publish deferred (free=%u, maxAlloc=%u)\n",
                        ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        }
      }
    }
    Frame frame{};
    static uint32_t publishFailureAt = 0;
    static bool publishFailureLogged = false;
    while (xQueueReceive(frames, &frame, 0) == pdTRUE) {
      if (frame.bleGeneration != bleEpoch || frame.mqttGeneration != mqttEpoch) continue;
      const uint16_t id = mqtt.publish(frame.length == 20 ? "jkbms/bms/ack" : "jkbms/bms/telemetry",
                   frame.length == 20 ? 1 : 0, false,
                   reinterpret_cast<const char*>(frame.bytes), frame.length);
      if (id == 0 && (!publishFailureLogged || uint32_t(millis() - publishFailureAt) >= 1000)) {
        publishFailureLogged = true;
        publishFailureAt = millis();
        bridgeLog.printf("MQTT frame publish failed (bytes=%u, free=%u, maxAlloc=%u)\n",
                      static_cast<unsigned>(frame.length), ESP.getFreeHeap(), ESP.getMaxAllocHeap());
      }
    }
  }
  delay(5);
}
