#pragma once
#include <Arduino.h>
#include "LogBuffer.h"

class BridgeLog {
  LogBuffer<4096> buffer_;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  int listener_ = -1, viewer_ = -1;
  uint64_t cursor_ = 0;
  uint32_t retryAt_ = 0, progressAt_ = 0;
  void record(const char* message, size_t length);
  void disconnectViewer();
 public:
  static constexpr uint16_t port = 2323;
  void println(const char* message);
  void printf(const char* format, ...) __attribute__((format(printf, 2, 3)));
  // Only the Arduino loop touches sockets; callbacks only append bounded text.
  void tick(uint32_t now, bool wifiConnected);
};

extern BridgeLog bridgeLog;
