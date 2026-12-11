#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Transport framing only. Python owns checksums, record types, and BMS registers.
class FrameAssembler {
  uint8_t data_[300]{};
  size_t used_ = 0;
  size_t expected_ = 0;
  uint32_t last_ = 0;
 public:
  void reset() { used_ = expected_ = 0; }
  template <typename Emit>
  void feed(const uint8_t* bytes, size_t length, uint32_t now, Emit emit) {
    if (used_ && static_cast<uint32_t>(now - last_) > 1000) reset();
    last_ = now;
    for (size_t i = 0; i < length; ++i) {
      data_[used_++] = bytes[i];
      if (!expected_) {
        if (used_ < 4) continue;
        const uint8_t telemetry[] = {0x55, 0xAA, 0xEB, 0x90};
        const uint8_t ack[] = {0xAA, 0x55, 0x90, 0xEB};
        if (!memcmp(data_, telemetry, 4)) expected_ = 300;
        else if (!memcmp(data_, ack, 4)) expected_ = 20;
        else { memmove(data_, data_ + 1, 3); used_ = 3; }
      } else if (used_ == expected_) {
        if (expected_ == 300 || data_[4] == 0xC8) emit(data_, expected_);
        reset();
      } else if (expected_ == 300 && used_ > 4) {
        // Recover from a truncated frame when a subsequent frame header arrives.
        const uint8_t header[] = {0x55, 0xAA, 0xEB, 0x90};
        if (!memcmp(data_ + used_ - 4, header, 4)) {
          memcpy(data_, header, 4); used_ = 4;
        }
      }
    }
  }
};
