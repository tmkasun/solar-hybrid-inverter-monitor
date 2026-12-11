#include "LocalStatus.h"
#include <cassert>
#include <iostream>
#include <vector>

static void seal(uint8_t* data, size_t size) {
  data[size - 1] = 0;
  for (size_t i = 0; i + 1 < size; ++i) data[size - 1] += data[i];
}

int main() {
  uint8_t frame[300] = {0x55, 0xAA, 0xEB, 0x90, 0x02};
  for (int32_t expected : {0, 6250, -6250, INT32_MIN, INT32_MAX}) {
    const uint32_t raw = uint32_t(expected);
    for (int i = 0; i < 4; ++i) frame[126 + i] = uint8_t(raw >> (8 * i));
    seal(frame, sizeof(frame));
    int32_t actual = 123;
    assert(LocalStatus::decodeCurrent(frame, sizeof(frame), actual) && actual == expected);
    assert(!LocalStatus::decodeCurrent(frame, 299, actual));
    frame[299] ^= 1;
    assert(!LocalStatus::decodeCurrent(frame, sizeof(frame), actual));
    frame[4] = 1; seal(frame, sizeof(frame));
    assert(!LocalStatus::decodeCurrent(frame, sizeof(frame), actual));
    frame[4] = 3; seal(frame, sizeof(frame));
    assert(!LocalStatus::decodeCurrent(frame, sizeof(frame), actual));
    frame[4] = 2;
  }
  frame[0] = 0; seal(frame, sizeof(frame));
  int32_t ignored;
  assert(!LocalStatus::decodeCurrent(frame, sizeof(frame), ignored));

  LocalStatus::Current current;
  assert(!current.fresh(0, 0));
  current.valid = true; current.at = UINT32_MAX - 100; current.generation = 2;
  assert(current.fresh(50, 2));
  assert(!current.fresh(50, 3));
  assert(current.fresh(current.at + 10000, 2));
  assert(!current.fresh(current.at + 10001, 2));
  current.valid = false;
  assert(!current.fresh(50, 2));

  // A connected but silent link must recover, with a full startup grace period.
  const uint32_t readyAt = UINT32_MAX - 5000;
  assert(!current.stalled(readyAt + 29999, 2, readyAt));
  assert(current.stalled(readyAt + 30000, 2, readyAt));
  current.valid = true; current.generation = 2; current.at = readyAt + 20000;
  assert(!current.stalled(readyAt + 30000, 2, readyAt));
  assert(!current.stalled(current.at + 29999, 2, readyAt));
  assert(current.stalled(current.at + 30000, 2, readyAt));
  assert(current.stalled(readyAt + 30000, 3, readyAt)); // Old session reading.
  current.at = readyAt - 1000; // A reading received during local initialization.
  assert(!current.stalled(readyAt + 29999, 2, readyAt));
  assert(current.stalled(readyAt + 30000, 2, readyAt));

  uint8_t request[20];
  // Exact Python build_command(reg, length=0) wire fixtures.
  const uint8_t expected97[20] = {0xAA, 0x55, 0x90, 0xEB, 0x97, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x11};
  const uint8_t expected96[20] = {0xAA, 0x55, 0x90, 0xEB, 0x96, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
  LocalStatus::startupRequest(0x97, request);
  assert(!memcmp(request, expected97, sizeof(request)));
  LocalStatus::startupRequest(0x96, request);
  assert(!memcmp(request, expected96, sizeof(request)));
  uint8_t ack[20] = {0xAA, 0x55, 0x90, 0xEB, 0xC8, 1, 1};
  seal(ack, sizeof(ack));
  bool accepted = false;
  assert(LocalStatus::decodeAck(ack, sizeof(ack), accepted) && accepted);
  ack[6] = 0; seal(ack, sizeof(ack));
  assert(LocalStatus::decodeAck(ack, sizeof(ack), accepted) && !accepted);
  ack[19] ^= 1;
  assert(!LocalStatus::decodeAck(ack, sizeof(ack), accepted));
  assert(!LocalStatus::decodeAck(ack, 19, accepted));

  using Action = LocalStatus::Startup::Action;
  LocalStatus::Startup startup;
  assert(startup.tick(0) == Action::DeviceInfo);
  assert(startup.tick(1499) == Action::Wait);
  assert(startup.tick(1500) == Action::DeviceInfo); // Retry.
  startup.acknowledge(true, 1600);
  assert(startup.tick(2000) == Action::Wait);
  startup.acknowledge(true, 2500); // Late retry ACK extends quarantine.
  assert(startup.tick(3999) == Action::Wait);
  assert(startup.tick(4000) == Action::Settings);
  startup.acknowledge(true, 4100);
  assert(startup.tick(5599) == Action::Wait); // No server ownership yet.
  assert(startup.tick(5600) == Action::Ready);
  assert(startup.tick(6000) == Action::Ready); // No background local writes.

  LocalStatus::Startup timeout;
  assert(timeout.tick(0) == Action::DeviceInfo);
  assert(timeout.tick(1500) == Action::DeviceInfo);
  assert(timeout.tick(3000) == Action::DeviceInfo);
  assert(timeout.tick(4500) == Action::Failed);
  LocalStatus::Startup rejected;
  rejected.tick(0); rejected.acknowledge(false, 10);
  assert(rejected.tick(10) == Action::Failed);
  LocalStatus::Startup noisy;
  noisy.tick(0); noisy.acknowledge(true, 10);
  for (uint32_t now = 1010; now < 5010; now += 1000) {
    noisy.acknowledge(true, now);
    assert(noisy.tick(now) == Action::Wait);
  }
  assert(noisy.tick(5010) == Action::Failed); // Bounded quarantine.
  LocalStatus::Startup wrapped;
  assert(wrapped.tick(UINT32_MAX - 100) == Action::DeviceInfo);
  wrapped.acknowledge(true, UINT32_MAX - 50);
  assert(wrapped.tick(1448) == Action::Wait);
  assert(wrapped.tick(1449) == Action::Settings);

  LocalStatus::Carousel carousel;
  const uint32_t start = UINT32_MAX - 100;
  carousel.begin(start);
  carousel.tick(start + 3999); assert(carousel.page == 0 && !carousel.sliding);
  carousel.tick(start + 4000); assert(carousel.sliding && carousel.offset(start + 4000) == 0);
  carousel.tick(start + 4150); assert(carousel.offset(start + 4150) == 64);
  carousel.tick(start + 4300); assert(carousel.page == 1 && !carousel.sliding);
  carousel.tick(start + 8299); assert(!carousel.sliding);
  carousel.tick(start + 8300); assert(carousel.sliding && carousel.nextPage() == 2);
  carousel.tick(start + 8600); assert(carousel.page == 2 && !carousel.sliding);
  carousel.tick(start + 12599); assert(!carousel.sliding);
  carousel.tick(start + 12600); assert(carousel.sliding && carousel.nextPage() == 0);
  carousel.tick(start + 12900); assert(carousel.page == 0 && !carousel.sliding);

  for (auto sound : {LocalStatus::Sound::WifiUp, LocalStatus::Sound::WifiDown,
                     LocalStatus::Sound::BmsUp, LocalStatus::Sound::BmsDown}) {
    LocalStatus::Melody melody;
    assert(melody.tick(0) == -1);
    melody.start(sound, start);
    std::vector<int> notes;
    int last = -1;
    for (uint32_t elapsed = 0; elapsed < 600; ++elapsed) {
      int frequency = melody.tick(start + elapsed);
      if (frequency > 0) notes.push_back(frequency);
      if (frequency >= 0) last = frequency;
    }
    const bool bms = sound == LocalStatus::Sound::BmsUp || sound == LocalStatus::Sound::BmsDown;
    const bool up = sound == LocalStatus::Sound::WifiUp || sound == LocalStatus::Sound::BmsUp;
    assert(notes.size() == (bms ? 3 : 2));
    assert(up ? notes.front() < notes.back() : notes.front() > notes.back());
    assert(last == 0 && !melody.active);
    assert(melody.tick(start + 1000) == -1);
  }
  std::cout << "Local current, startup requests, carousel and melody tests passed\n";
}
