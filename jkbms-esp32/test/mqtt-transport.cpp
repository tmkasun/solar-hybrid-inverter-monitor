// Compile the actual patched library methods against a controllable TCP sink.
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <vector>

#define SEMAPHORE_TAKE() ((void)0)
#define SEMAPHORE_GIVE() ((void)0)
#define log_i(...) ((void)0)
#define log_w(...) ((void)0)
#define ASYNC_WRITE_FLAG_COPY 1
#define ASYNC_TCP_SSL_ENABLED 0
#define GET_FREE_MEMORY() 100000
#define MQTT_MIN_FREE_MEMORY 4096
static uint32_t clockMs = 1;
uint32_t millis() { return clockMs; }

namespace AsyncMqttClientInternals {
struct { uint8_t DISCONNECT = 14; } PacketType;
struct OutPacket {
  OutPacket* next = nullptr;
  std::vector<uint8_t> bytes;
  uint16_t id = 1;
  bool done = true;
  explicit OutPacket(std::vector<uint8_t> data) : bytes(data) {}
  virtual ~OutPacket() = default;
  size_t size() const { return bytes.size(); }
  const uint8_t* data(size_t offset) const { return bytes.data() + offset; }
  uint8_t packetType() const { return 3; }
  uint16_t packetId() const { return id; }
  bool released() const { return done; }
  void release() { done = true; }
};
struct PublishOutPacket : OutPacket {
  PublishOutPacket(const char*, uint8_t qos, bool, const char* payload, size_t length)
      : OutPacket(std::vector<uint8_t>(payload, payload + length)) { done = qos == 0; }
};
}

struct FakeClient {
  std::vector<size_t> accept;
  std::vector<uint8_t> wire;
  size_t attempt = 0, sends = 0;
  size_t space() const { return 10000; }
  size_t add(const char* data, size_t length, uint8_t) {
    const size_t accepted = attempt < accept.size() ? std::min(accept[attempt], length) : length;
    ++attempt;
    wire.insert(wire.end(), data, data + accepted);
    return accepted;
  }
  void send() { ++sends; }
  void close() {}
};

class AsyncMqttClient {
 public:
  FakeClient _client;
  AsyncMqttClientInternals::OutPacket* _head = nullptr;
  AsyncMqttClientInternals::OutPacket* _tail = nullptr;
  size_t _sent = 0;
  enum { CONNECTED } _state = CONNECTED;
  uint32_t _lastClientActivity = 0, _lastServerActivity = 0, _lastPingRequestTime = 0;
  uint16_t _keepAlive = 20;
  bool disconnected = false;
  std::vector<std::function<void(uint16_t)>> _onPublishUserCallbacks;
  ~AsyncMqttClient() {
    while (_head) { auto* next = _head->next; delete _head; _head = next; }
  }
  void _freeCurrentParsedPacket() {}
  void disconnect(bool) { disconnected = true; }
  void _sendPing() { _lastPingRequestTime = millis(); }
  void _handleQueue();
  void _addBack(AsyncMqttClientInternals::OutPacket*);
  void _onPoll();
  void _onPubAck(uint16_t);
  uint16_t publish(const char*, uint8_t, bool, const char*, size_t, bool = false, uint16_t = 0);
};

static int detachedCallbacks = 0, clearedEvents = 0, abortedConnections = 0;
void tcp_arg(void*, void*) { ++detachedCallbacks; }
void tcp_sent(void*, void*) { ++detachedCallbacks; }
void tcp_recv(void*, void*) { ++detachedCallbacks; }
void tcp_err(void*, void*) { ++detachedCallbacks; }
void tcp_poll(void*, void*, int) { ++detachedCallbacks; }
void _tcp_clear_events(void*) { ++clearedEvents; }
void _tcp_recved(void*, int, size_t) {}
void _tcp_abort(void*, int) {
  assert(detachedCallbacks == 5 && clearedEvents == 1);
  ++abortedConnections;
}
struct AsyncClient {
  void* _pcb = this;
  int _closed_slot = 0, gracefulCloses = 0;
  size_t _rx_ack_len = 0;
  void* _discard_cb_arg = nullptr;
  std::function<void(void*, AsyncClient*)> _discard_cb;
  void _close() { ++gracefulCloses; _pcb = nullptr; }
  void close(bool);
};

#include "mqtt-under-test.inc"

int main() {
  // Force close aborts unsent bytes and detaches callbacks before aborting;
  // otherwise stale connection events can interfere with a replacement session.
  {
    AsyncClient client;
    int disconnects = 0;
    client._discard_cb = [&](void*, AsyncClient*) { ++disconnects; };
    client.close(true);
    assert(!client._pcb && abortedConnections == 1 && disconnects == 1);
    assert(client.gracefulCloses == 0);
    AsyncClient graceful;
    graceful.close(false);
    assert(graceful.gracefulCloses == 1 && abortedConnections == 1);
  }
  const std::vector<uint8_t> data = {0x30, 6, 0, 1, 't', 0x55, 0xAA, 0x90};
  // No bytes accepted: retain the entire packet and retry on the next poll.
  {
    AsyncMqttClient mqtt;
    mqtt._client.accept = {0};
    mqtt._addBack(new AsyncMqttClientInternals::OutPacket(data));
    assert(mqtt._head && mqtt._sent == 0 && mqtt._client.wire.empty());
    assert(mqtt._client.sends == 0);
    mqtt._onPoll();
    assert(!mqtt._head && mqtt._client.wire == data);
  }
  // Partial acceptance followed by backpressure must preserve the unsent suffix.
  {
    AsyncMqttClient mqtt;
    mqtt._client.accept = {3, 0};
    mqtt._addBack(new AsyncMqttClientInternals::OutPacket(data));
    assert(mqtt._head && mqtt._sent == 3);
    mqtt._onPoll();
    assert(!mqtt._head && mqtt._client.wire == data);
  }
  // A QoS 0 packet is destroyed inside publish(). ASan catches reading its ID later.
  {
    AsyncMqttClient mqtt;
    assert(mqtt.publish("t", 0, false, "abc", 3) == 1);
    assert(!mqtt._head);
  }
  // Broker PUBACK immediately releases frames queued behind a QoS 1 publish.
  {
    AsyncMqttClient mqtt;
    mqtt.publish("ack", 1, false, "ack", 3);
    mqtt._addBack(new AsyncMqttClientInternals::OutPacket(data));
    bool acknowledged = false;
    mqtt._onPublishUserCallbacks.push_back([&](uint16_t id) { acknowledged = id == 1; });
    mqtt._onPubAck(1);
    assert(acknowledged && !mqtt._head);
    std::vector<uint8_t> expected = {'a', 'c', 'k'};
    expected.insert(expected.end(), data.begin(), data.end());
    assert(mqtt._client.wire == expected);
  }
  // Outbound telemetry must not cancel the timeout for a missing PINGRESP.
  {
    AsyncMqttClient mqtt;
    clockMs = 100;
    mqtt._sendPing();
    mqtt._addBack(new AsyncMqttClientInternals::OutPacket(data));
    assert(mqtt._lastPingRequestTime == 100);
    clockMs = 40100;
    mqtt._onPoll();
    assert(mqtt.disconnected);
  }
  std::cout << "MQTT backpressure, packet lifetime, PUBACK, keepalive and forced-close tests passed\n";
}
