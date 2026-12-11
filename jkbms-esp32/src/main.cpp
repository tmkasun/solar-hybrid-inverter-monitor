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
std::atomic<uint32_t> bleEpoch{0}, mqttEpoch{0};
QueueHandle_t frames, commands, startupAcks, sounds;
StatusUi statusUi;
std::atomic<bool> wifiReady{false}, wifiEverConnected{false};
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
    Serial.println("OTA disabled: configure OTA_PASSWORD");
    return;
  }
  ArduinoOTA.setHostname(mqttId);
  ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() {
    otaUpdating = true;
    // ArduinoOTA.handle() blocks during transfer, including network waits.
    // Keep the BLE worker watched while temporarily unwatching this task.
    ESP_ERROR_CHECK(esp_task_wdt_delete(nullptr));
    Serial.println("OTA update started");
  });
  ArduinoOTA.onEnd([]() { Serial.println("OTA complete; rebooting"); });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("OTA error: %u\n", static_cast<unsigned>(error));
  });
}

void handleOta() {
  if (!OTA_PASSWORD[0]) return;
  static bool started = false;
  if (WiFi.status() != WL_CONNECTED) {
    if (started) ArduinoOTA.end();
    started = false;
    return;
  }
  if (!started) {
    ArduinoOTA.begin();
    started = true;
    Serial.printf("OTA ready: %s.local (%s), port 3232\n", mqttId,
                  WiFi.localIP().toString().c_str());
  }
  ArduinoOTA.handle();
  // A successful upload reboots inside handle(); failures resume normal work.
  if (otaUpdating.exchange(false)) ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
}

void connectionSound(LocalStatus::Sound sound) {
  if (xQueueSend(sounds, &sound, 0) != pdTRUE) Serial.println("Sound queue full; dropping sound");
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
          && xQueueSend(startupAcks, &accepted, 0) != pdTRUE) Serial.println("Startup ACK queue full; dropping ACK");
      return;
    }
    if (!mqttReady || !bleReady) return; // Never replay frames after an outage.
    Frame frame{};
    frame.bleGeneration = bleEpoch;
    frame.mqttGeneration = mqttEpoch;
    frame.length = size;
    memcpy(frame.bytes, bytes, size);
    if (xQueueSend(frames, &frame, 0) != pdTRUE) Serial.println("Frame queue full; dropping frame");
  });
}

class Callbacks : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient*) override {
    portENTER_CRITICAL(&currentMux);
    const bool wasReady = bleReady.exchange(false);
    ++bleEpoch;
    currentReading.valid = false;
    portEXIT_CRITICAL(&currentMux);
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
    while (xQueueReceive(startupAcks, &accepted, 0) == pdTRUE) startup.acknowledge(accepted, millis());
    const auto action = startup.tick(millis());
    if (action == LocalStatus::Startup::Action::Ready) return true;
    if (action == LocalStatus::Startup::Action::Failed) return false;
    if (action == LocalStatus::Startup::Action::DeviceInfo || action == LocalStatus::Startup::Action::Settings) {
      uint8_t request[20];
      LocalStatus::startupRequest(action == LocalStatus::Startup::Action::DeviceInfo ? 0x97 : 0x96, request);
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
    if (!found) return false;
  }
  if (!client->connect(address, true)) return false;
  auto service = client->getService(NimBLEUUID(static_cast<uint16_t>(0xFFE0)));
  characteristic = service ? service->getCharacteristic(NimBLEUUID(static_cast<uint16_t>(0xFFE1))) : nullptr;
  if (!characteristic || !characteristic->canNotify() || !characteristic->canWriteNoResponse()) {
    client->disconnect(); return false;
  }
  assembler.reset();
  const uint32_t generation = ++bleEpoch;
  xQueueReset(startupAcks);
  if (!characteristic->subscribe(true, notification)) { client->disconnect(); return false; }
  if (!initializeBms()) {
    Serial.println("BMS local initialization failed; reconnecting");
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
  Serial.println("BMS BLE connected");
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
        Serial.println("BMS telemetry stalled for 30s; reconnecting BLE");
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
        characteristic->writeValue(command.bytes, sizeof(command.bytes), false);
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
    bridgeStatusDirty = true;
    bmsStatusDirty = true;
    cmdSubDirty = true;
    ++mqttEpoch;
    mqttConnecting = false;
    mqttReady = true;
    Serial.println("MQTT connected");
  });
  mqtt.onDisconnect([](AsyncMqttClientDisconnectReason reason) {
    mqttReady = false;
    mqttConnecting = false;
    bridgeOnlineAcked = false;
    portENTER_CRITICAL(&mqttMux);
    bridgeStatusPubId = 0;
    earlyPubAckId = 0;
    portEXIT_CRITICAL(&mqttMux);
    ++mqttEpoch;
    Serial.printf("MQTT disconnected: %d\n", static_cast<int>(reason));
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
    if (ackedOnline) Serial.println("MQTT bridge online acknowledged");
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
      if (xQueueSend(commands, &command, 0) != pdTRUE) Serial.println("Command queue full; dropping command");
      received = 0;
    }
  });
  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      wifiEverConnected = true;
      if (!wifiReady.exchange(true)) connectionSound(LocalStatus::Sound::WifiUp);
      Serial.printf("Wi-Fi connected (RSSI=%d dBm)\n", WiFi.RSSI());
    } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      if (wifiReady.exchange(false)) connectionSound(LocalStatus::Sound::WifiDown);
      Serial.printf("Wi-Fi disconnected: reason=%u\n",
                    static_cast<unsigned>(info.wifi_sta_disconnected.reason));
    }
  });
  WiFi.mode(WIFI_STA);
  // ESP-IDF 4.4 requires modem sleep for Wi-Fi/BLE coexistence.
  // Set Arduino's saved policy too, so reconnects keep the same mode.
  WiFi.setSleep(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));
  Serial.println("Initializing BLE (Wi-Fi modem sleep enabled)");
  NimBLEDevice::init("");
  Serial.println("BLE initialized");
  xTaskCreate(bleWorker, "bms-ble", 8192, nullptr, 1, nullptr);
}

void loop() {
  esp_task_wdt_reset();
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
    Serial.printf("Health: uptime=%lu wifi=%d rssi=%d mqtt=%d onlineAck=%d ble=%d telemetryAgeMs=%lu free=%u maxAlloc=%u\n",
                  static_cast<unsigned long>(diagnosticAt), int(wifiReady.load()), WiFi.RSSI(),
                  int(mqttReady.load()), int(bridgeOnlineAcked.load()), int(bleReady.load()),
                  static_cast<unsigned long>(current.valid ? uint32_t(diagnosticAt - current.at) : UINT32_MAX),
                  ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  }
  static uint32_t wifiRetry = 0, mqttRetry = 0, mqttBackoff = 1000, connectingAt = 0, healthThrottleAt = 0;
  static bool healthThrottle = false;
  if (WiFi.status() != WL_CONNECTED) {
    if (static_cast<int32_t>(millis() - wifiRetry) >= 0) {
      WiFi.reconnect(); wifiRetry = millis() + 10000;
    }
  } else if (!mqttReady && !mqttConnecting && static_cast<int32_t>(millis() - mqttRetry) >= 0) {
    mqttConnecting = true; connectingAt = millis();
    mqtt.connect();
    mqttRetry = millis() + mqttBackoff;
    mqttBackoff = min(mqttBackoff * 2, uint32_t(30000));
  }
  if (mqttConnecting && millis() - connectingAt > 10000) {
    mqtt.disconnect(true);
    mqttConnecting = false;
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
          Serial.println("MQTT command subscribe deferred");
        }
      }
      if (!healthThrottle && bridgeStatusDirty.exchange(false)) {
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
          if (ackedEarly) Serial.println("MQTT bridge online acknowledged");
        } else {
          bridgeStatusDirty = true;
          healthThrottle = true;
          healthThrottleAt = millis();
          Serial.printf("MQTT bridge status publish deferred (free=%u, maxAlloc=%u)\n",
                        ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        }
      }
      if (!healthThrottle && bmsStatusDirty.exchange(false)) {
        const bool bmsConnected = bleReady.load();
        if (mqtt.publish("jkbms/bms/status", 1, true, bmsConnected ? "connected" : "disconnected") == 0) {
          bmsStatusDirty = true;
          healthThrottle = true;
          healthThrottleAt = millis();
          Serial.printf("MQTT BMS status publish deferred (free=%u, maxAlloc=%u)\n",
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
        Serial.printf("MQTT frame publish failed (bytes=%u, free=%u, maxAlloc=%u)\n",
                      static_cast<unsigned>(frame.length), ESP.getFreeHeap(), ESP.getMaxAllocHeap());
      }
    }
  }
  delay(5);
}
