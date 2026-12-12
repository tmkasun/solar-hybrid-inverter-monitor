#pragma once
#include <stddef.h>
#include <stdint.h>

// Caller supplies synchronization. Each reader has its own absolute cursor;
// short writes advance only that cursor, and slow readers cannot grow memory.
template <size_t Capacity>
class LogBuffer {
  static_assert(Capacity > 0, "Log buffer must have storage");
  char bytes_[Capacity]{};
  uint64_t end_ = 0;
 public:
  uint64_t oldest() const { return end_ > Capacity ? end_ - Capacity : 0; }
  void append(const char* data, size_t length) {
    for (size_t i = 0; i < length; ++i) bytes_[end_++ % Capacity] = data[i];
  }
  size_t peek(uint64_t& cursor, char* output, size_t limit) const {
    if (cursor < oldest()) cursor = oldest();
    if (cursor > end_) cursor = end_;
    const size_t available = static_cast<size_t>(end_ - cursor);
    const size_t length = available < limit ? available : limit;
    for (size_t i = 0; i < length; ++i) output[i] = bytes_[(cursor + i) % Capacity];
    return length;
  }
};
