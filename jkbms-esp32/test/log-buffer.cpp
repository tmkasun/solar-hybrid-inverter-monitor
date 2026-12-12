#include "LogBuffer.h"
#include <cassert>
#include <iostream>
#include <string>

int main() {
  LogBuffer<8> buffer;
  uint64_t viewer = 0;
  char output[16];
  assert(buffer.peek(viewer, output, sizeof(output)) == 0);
  buffer.append("hello", 5);
  assert(buffer.peek(viewer, output, 3) == 3);
  assert(std::string(output, 3) == "hel");
  // A rejected send doesn't advance the cursor; partial sends retry the suffix.
  assert(buffer.peek(viewer, output, 3) == 3);
  viewer += 2;
  assert(buffer.peek(viewer, output, 3) == 3);
  assert(std::string(output, 3) == "llo");
  viewer += 3;
  assert(buffer.peek(viewer, output, sizeof(output)) == 0);
  buffer.append(" world", 6);
  assert(buffer.oldest() == 3);
  assert(buffer.peek(viewer, output, sizeof(output)) == 6);
  assert(std::string(output, 6) == " world");
  // Reconnecting viewers see recent history; slow viewers skip overwritten data.
  uint64_t reconnect = buffer.oldest();
  assert(buffer.peek(reconnect, output, sizeof(output)) == 8);
  assert(std::string(output, 8) == "lo world");
  uint64_t slow = 0;
  assert(buffer.peek(slow, output, sizeof(output)) == 8 && slow == 3);
  buffer.append("0123456789ABCDEF", 16);
  assert(buffer.peek(slow, output, sizeof(output)) == 8);
  assert(std::string(output, 8) == "89ABCDEF");
  assert(buffer.peek(slow, output, 0) == 0);
  LogBuffer<1> tiny;
  tiny.append("ab", 2);
  uint64_t cursor = 0;
  assert(tiny.peek(cursor, output, 1) == 1 && output[0] == 'b');
  std::cout << "Log history, partial-send, overflow and reconnect tests passed\n";
}
