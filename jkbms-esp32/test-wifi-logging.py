#!/usr/bin/env python3
"""Run the actual log server on localhost using small Arduino/lwIP adapters."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="jkbms-wifi-log-") as directory:
    path = Path(directory)
    (path / "Arduino.h").write_text("""
#pragma once
#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <string>
using portMUX_TYPE = pthread_mutex_t;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define portENTER_CRITICAL(mux) pthread_mutex_lock(mux)
#define portEXIT_CRITICAL(mux) pthread_mutex_unlock(mux)
extern uint32_t fakeMillis;
inline uint32_t millis() { return fakeMillis; }
struct FakeSerial {
  std::string output;
  size_t write(const uint8_t* data, size_t size) {
    output.append(reinterpret_cast<const char*>(data), size);
    return size;
  }
};
extern FakeSerial Serial;
""")
    (path / "lwip").mkdir()
    (path / "lwip/sockets.h").write_text("""
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
ssize_t logTestSend(int, const void*, size_t, int);
#define send logTestSend
""")
    subprocess.run([
        "c++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-pthread",
        "-I", directory, "-I", str(root / "include"),
        str(root / "src/BridgeLog.cpp"), str(root / "test/wifi-logging.cpp"),
        "-o", str(path / "test"),
    ], check=True)
    subprocess.run([str(path / "test")], check=True, timeout=10)
