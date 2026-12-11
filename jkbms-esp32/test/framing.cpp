#include "FrameAssembler.h"
#include <vector>
#include <cassert>
#include <iostream>

int main() {
  FrameAssembler parser;
  std::vector<std::vector<uint8_t>> results;
  auto emit = [&](const uint8_t* data, size_t length) { results.emplace_back(data, data + length); };
  std::vector<uint8_t> telemetry(300, 0);
  telemetry[0] = 0x55; telemetry[1] = 0xAA; telemetry[2] = 0xEB; telemetry[3] = 0x90;
  std::vector<uint8_t> ack(20, 0);
  ack[0] = 0xAA; ack[1] = 0x55; ack[2] = 0x90; ack[3] = 0xEB; ack[4] = 0xC8;
  // Every possible fragmentation boundary, including inside headers.
  for (size_t boundary = 1; boundary < telemetry.size(); ++boundary) {
    parser.reset(); results.clear();
    parser.feed(telemetry.data(), boundary, 10, emit);
    parser.feed(telemetry.data() + boundary, telemetry.size() - boundary, 20, emit);
    assert(results.size() == 1 && results[0] == telemetry);
  }
  for (size_t boundary = 1; boundary < ack.size(); ++boundary) {
    parser.reset(); results.clear();
    parser.feed(ack.data(), boundary, 10, emit);
    parser.feed(ack.data() + boundary, ack.size() - boundary, 20, emit);
    assert(results.size() == 1 && results[0] == ack);
  }
  results.clear(); parser.reset();
  std::vector<uint8_t> combined = {'A','T','\r','\n'};
  combined.insert(combined.end(), telemetry.begin(), telemetry.end());
  combined.insert(combined.end(), ack.begin(), ack.end());
  combined.insert(combined.end(), telemetry.begin(), telemetry.end());
  parser.feed(combined.data(), combined.size(), 30, emit);
  assert(results.size() == 3 && results[0] == telemetry && results[1] == ack && results[2] == telemetry);
  // An abandoned partial frame must not contaminate a later frame.
  results.clear(); parser.reset();
  parser.feed(telemetry.data(), 50, 100, emit);
  parser.feed(telemetry.data(), 300, 1200, emit);
  assert(results.size() == 1 && results[0] == telemetry);
  results.clear(); parser.reset();
  parser.feed(telemetry.data(), 50, 100, emit);
  parser.feed(telemetry.data(), 300, 200, emit);
  assert(results.size() == 1 && results[0] == telemetry);
  std::cout << "Firmware framing tests passed\n";
}
