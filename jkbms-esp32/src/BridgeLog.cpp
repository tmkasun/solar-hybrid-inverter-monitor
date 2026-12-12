#include "BridgeLog.h"
#include <errno.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

BridgeLog bridgeLog;

void BridgeLog::record(const char* message, size_t length) {
  char prefix[24];
  const size_t prefixLength = snprintf(prefix, sizeof(prefix), "[%lu ms] ",
                                      static_cast<unsigned long>(millis()));
  portENTER_CRITICAL(&mux_);
  buffer_.append(prefix, prefixLength);
  buffer_.append(message, length);
  buffer_.append("\r\n", 2);
  portEXIT_CRITICAL(&mux_);
  Serial.write(reinterpret_cast<const uint8_t*>(message), length);
  Serial.write(reinterpret_cast<const uint8_t*>("\r\n"), 2);
}

void BridgeLog::println(const char* message) { record(message, strlen(message)); }

void BridgeLog::printf(const char* format, ...) {
  char message[384];
  va_list args;
  va_start(args, format);
  const int result = vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  if (result < 0) return;
  size_t length = static_cast<size_t>(result);
  if (length >= sizeof(message)) length = sizeof(message) - 1;
  while (length && (message[length - 1] == '\n' || message[length - 1] == '\r')) --length;
  record(message, length);
}

void BridgeLog::disconnectViewer() {
  if (viewer_ >= 0) close(viewer_);
  viewer_ = -1;
}

void BridgeLog::tick(uint32_t now, bool wifiConnected) {
  if (!wifiConnected) {
    disconnectViewer();
    if (listener_ >= 0) close(listener_);
    listener_ = -1;
    retryAt_ = now;
    return;
  }
  if (listener_ < 0) {
    if (static_cast<int32_t>(now - retryAt_) < 0) return;
    retryAt_ = now + 5000;
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return;
    const int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0
        || bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0
        || listen(fd, 1) < 0) {
      close(fd);
      return;
    }
    listener_ = fd;
    printf("Wi-Fi logs ready: TCP port %u", static_cast<unsigned>(port));
  }
  const int incoming = accept(listener_, nullptr, nullptr);
  if (incoming >= 0) {
    if (viewer_ >= 0 || fcntl(incoming, F_SETFL, O_NONBLOCK) < 0) {
      close(incoming);
    } else {
      viewer_ = incoming;
      portENTER_CRITICAL(&mux_);
      cursor_ = buffer_.oldest();
      portEXIT_CRITICAL(&mux_);
      progressAt_ = now;
    }
  }
  if (viewer_ < 0) return;
  // Input is discarded: this is a read-only log viewer, not a command shell.
  char input[64];
  const int received = recv(viewer_, input, sizeof(input), MSG_DONTWAIT);
  if (received == 0 || (received < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
    disconnectViewer();
    return;
  }
  char pending[256];
  portENTER_CRITICAL(&mux_);
  const size_t length = buffer_.peek(cursor_, pending, sizeof(pending));
  portEXIT_CRITICAL(&mux_);
  if (!length) { progressAt_ = now; return; }
  const int sent = send(viewer_, pending, length, MSG_DONTWAIT);
  if (sent > 0) {
    cursor_ += static_cast<size_t>(sent);
    progressAt_ = now;
  } else if (sent == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
             || uint32_t(now - progressAt_) >= 5000) {
    disconnectViewer();
  }
}
