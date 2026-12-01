// Desktop test fixture standing in for ESP-IDF's <esp_random.h>, so
// entropy_esp32.cpp can be compiled and actually exercised off-hardware.
//
// NOT random, and not pretending to be: a fixed-seed xorshift64. Its only
// job is to vary enough that entropy_init()'s dead-source gate passes, so
// that the gate -- and the radio check in front of it -- can be tested at
// all. The stuck-source hook does the other half, making the gate's reject
// path reachable; the real RNG cannot be told to fail on demand.
#pragma once

#include <cstddef>
#include <cstdint>

/// Test hook: when true, esp_fill_random() returns all-zero buffers, which
/// entropy_init()'s health check must reject. Stub-only; nothing in src/
/// references it.
inline bool &esp_random_stub_stuck() {
  static bool stuck = false;
  return stuck;
}

inline void esp_fill_random(void *buf, size_t len) {
  uint8_t *p = static_cast<uint8_t *>(buf);
  if (esp_random_stub_stuck()) {
    for (size_t i = 0; i < len; ++i)
      p[i] = 0;
    return;
  }
  static uint64_t s = 0x9E3779B97F4A7C15ull;
  for (size_t i = 0; i < len; ++i) {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    p[i] = static_cast<uint8_t>(s);
  }
}
