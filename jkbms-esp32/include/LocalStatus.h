#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace LocalStatus {
inline bool checksum(const uint8_t* data, size_t size) {
  if (!size) return false;
  uint8_t sum = 0;
  for (size_t i = 0; i + 1 < size; ++i) sum += data[i];
  return sum == data[size - 1];
}

// Deliberately only JK02_24S current; the backend remains the full codec.
inline bool decodeCurrent(const uint8_t* data, size_t size, int32_t& milliamps) {
  const uint8_t header[] = {0x55, 0xAA, 0xEB, 0x90, 0x02};
  if (size != 300 || memcmp(data, header, sizeof(header)) || !checksum(data, size)) return false;
  uint32_t raw = uint32_t(data[126]) | (uint32_t(data[127]) << 8)
               | (uint32_t(data[128]) << 16) | (uint32_t(data[129]) << 24);
  // Avoid implementation-defined unsigned-to-signed conversion.
  milliamps = raw <= INT32_MAX ? int32_t(raw) : -1 - int32_t(UINT32_MAX - raw);
  return true;
}

struct Current {
  int32_t milliamps = 0;
  uint32_t at = 0, generation = 0;
  bool valid = false;
  bool fresh(uint32_t now, uint32_t epoch) const {
    return valid && epoch == generation && uint32_t(now - at) <= 10000;
  }
  bool stalled(uint32_t now, uint32_t epoch, uint32_t readyAt) const {
    // Give every new connection a full grace period, even if startup received
    // a reading before readiness. Old generations cannot keep a new link alive.
    return uint32_t(now - readyAt) >= 30000
        && (!(valid && generation == epoch) || uint32_t(now - at) >= 30000);
  }
};

inline void startupRequest(uint8_t reg, uint8_t (&data)[20]) {
  memset(data, 0, sizeof(data));
  data[0] = 0xAA; data[1] = 0x55; data[2] = 0x90; data[3] = 0xEB; data[4] = reg;
  for (size_t i = 0; i < 19; ++i) data[19] += data[i];
}

inline bool decodeAck(const uint8_t* data, size_t size, bool& accepted) {
  const uint8_t header[] = {0xAA, 0x55, 0x90, 0xEB, 0xC8, 0x01};
  if (size != 20 || memcmp(data, header, sizeof(header)) || !checksum(data, size)) return false;
  accepted = data[6] == 1;
  return true;
}

// Sole command owner before readiness. Quiet periods drain retry ACKs between
// requests and before handing ownership to the server (ACKs have no register ID).
class Startup {
  uint8_t stage_ = 0, attempts_ = 0;
  bool waiting_ = false, draining_ = false, failed_ = false;
  uint32_t since_ = 0, drainAt_ = 0;
 public:
  enum class Action { Wait, DeviceInfo, Settings, Ready, Failed };
  void acknowledge(bool accepted, uint32_t now) {
    if (draining_) { since_ = now; return; }
    if (!waiting_) return;
    if (!accepted) { failed_ = true; return; }
    waiting_ = false; draining_ = true; since_ = drainAt_ = now;
  }
  Action tick(uint32_t now) {
    if (failed_) return Action::Failed;
    if (stage_ == 2) return Action::Ready;
    if (draining_) {
      if (uint32_t(now - drainAt_) >= 5000) { failed_ = true; return Action::Failed; }
      if (uint32_t(now - since_) < 1500) return Action::Wait;
      draining_ = false; attempts_ = 0;
      if (++stage_ == 2) return Action::Ready;
    }
    if (waiting_ && uint32_t(now - since_) < 1500) return Action::Wait;
    if (attempts_ == 3) { failed_ = true; return Action::Failed; }
    ++attempts_; waiting_ = true; since_ = now;
    return stage_ == 0 ? Action::DeviceInfo : Action::Settings;
  }
};

class Carousel {
  uint32_t since_ = 0;
 public:
  static constexpr uint8_t pageCount = 3;
  uint8_t page = 0;
  bool sliding = false;
  void begin(uint32_t now) { since_ = now; page = 0; sliding = false; }
  uint8_t nextPage() const { return uint8_t((page + 1) % pageCount); }
  void tick(uint32_t now) {
    if (!sliding && uint32_t(now - since_) >= 4000) { sliding = true; since_ = now; }
    else if (sliding && uint32_t(now - since_) >= 300) {
      page = nextPage(); sliding = false; since_ = now;
    }
  }
  int offset(uint32_t now) const {
    if (!sliding) return 0;
    uint32_t elapsed = uint32_t(now - since_);
    return int((elapsed < 300 ? elapsed : 300) * 128 / 300);
  }
};

enum class Sound : uint8_t { WifiUp, WifiDown, BmsUp, BmsDown };

// Caller queues events. tick() emits a new frequency only when a note changes.
class Melody {
  Sound sound_ = Sound::WifiUp;
  uint32_t since_ = 0;
  uint8_t step_ = 0;
 public:
  bool active = false;
  void start(Sound sound, uint32_t now) { sound_ = sound; since_ = now; step_ = 0; active = true; }
  int tick(uint32_t now) {
    if (!active) return -1;
    if (step_ && uint32_t(now - since_) < (step_ % 2 ? 90U : 60U)) return -1;
    since_ = now;
    const bool bms = sound_ == Sound::BmsUp || sound_ == Sound::BmsDown;
    const bool up = sound_ == Sound::WifiUp || sound_ == Sound::BmsUp;
    const uint8_t notes = bms ? 3 : 2;
    if (step_ >= notes * 2) { active = false; return 0; }
    const uint8_t step = step_++;
    if (step % 2) return 0;
    const uint8_t note = step / 2;
    return (bms ? 1800 : 900) + (up ? note : notes - 1 - note) * 400;
  }
};
} // namespace LocalStatus
