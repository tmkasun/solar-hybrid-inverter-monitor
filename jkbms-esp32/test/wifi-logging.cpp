#include "BridgeLog.h"
#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <sys/socket.h>
#include <unistd.h>

uint32_t fakeMillis = 0;
FakeSerial Serial;
static bool blocked = false;
static size_t writeLimit = 256;
ssize_t logTestSend(int fd, const void* data, size_t length, int flags) {
  if (blocked) { errno = EAGAIN; return -1; }
  return send(fd, data, length < writeLimit ? length : writeLimit, flags);
}

int viewer() {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(BridgeLog::port);
  assert(connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
  assert(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
  return fd;
}

std::string readLogs(int fd) {
  std::string result;
  char bytes[512];
  for (int i = 0; i < 30; ++i) {
    bridgeLog.tick(fakeMillis, true);
    const int count = recv(fd, bytes, sizeof(bytes), MSG_DONTWAIT);
    if (count > 0) result.append(bytes, count);
    usleep(1000);
  }
  return result;
}

int main() {
  bridgeLog.println("Boot before Wi-Fi");
  bridgeLog.tick(fakeMillis, false);
  bridgeLog.tick(fakeMillis, true);
  const int first = viewer();
  std::string logs = readLogs(first);
  assert(logs.find("[0 ms] Boot before Wi-Fi\r\n") != std::string::npos);
  assert(logs.find("Wi-Fi logs ready: TCP port 2323") != std::string::npos);
  assert(Serial.output.find("Boot before Wi-Fi\r\n") != std::string::npos);

  fakeMillis = 1234;
  writeLimit = 17; // Exercise short socket writes without losing the suffix.
  bridgeLog.printf("BLE error=%d\n", 7);
  assert(readLogs(first).find("[1234 ms] BLE error=7\r\n") != std::string::npos);
  const int second = viewer();
  bridgeLog.tick(fakeMillis, true);
  char byte;
  assert(recv(second, &byte, 1, 0) == 0); // Only one viewer; original survives.
  close(second);
  bridgeLog.println("Original viewer still connected");
  assert(readLogs(first).find("Original viewer still connected") != std::string::npos);

  const std::string usbBefore = Serial.output;
  send(first, "reboot\n", 7, 0); // Input must not execute or log anything.
  bridgeLog.tick(fakeMillis, true);
  assert(Serial.output == usbBefore);
  close(first);
  bridgeLog.tick(fakeMillis, true);
  const int reconnect = viewer();
  assert(readLogs(reconnect).find("Boot before Wi-Fi") != std::string::npos);

  blocked = true;
  bridgeLog.println("Slow viewer");
  bridgeLog.tick(fakeMillis, true);
  fakeMillis += 4999;
  bridgeLog.tick(fakeMillis, true);
  assert(recv(reconnect, &byte, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
  ++fakeMillis;
  bridgeLog.tick(fakeMillis, true); // Drop a viewer that cannot accept pending logs.
  assert(recv(reconnect, &byte, 1, 0) == 0);
  close(reconnect);
  blocked = false;
  const int afterSlow = viewer();
  assert(readLogs(afterSlow).find("Slow viewer") != std::string::npos);

  bridgeLog.tick(fakeMillis, false);
  assert(recv(afterSlow, &byte, 1, 0) == 0);
  close(afterSlow);
  bridgeLog.println("Recorded while offline");
  bridgeLog.tick(fakeMillis, true);
  const int afterWifi = viewer();
  assert(readLogs(afterWifi).find("Recorded while offline") != std::string::npos);
  close(afterWifi);
  bridgeLog.tick(fakeMillis, false);
  std::cout << "Wi-Fi log socket, USB mirror, history, short writes, slow viewer and reconnect tests passed\n";
}
