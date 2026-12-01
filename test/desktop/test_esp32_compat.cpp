// The ESP32 target of the port: compiled with -DARDUINO_ARCH_ESP32 so that
// wifi_compat.hpp takes its <WiFi.h> branch, MAC_IS_REVERSED flips, and
// entropy_esp32.cpp is the backend providing Mads::entropy_init/entropy_fill
// -- then exercises the behaviour of that backend's two gates.
//
// Deliberately NOT built with -DARDUINO, even though a board build defines
// it: ArduinoJson's ArduinoJson.hpp keys off ARDUINO to #include <Arduino.h>,
// and stubbing the whole of Arduino.h (String, Print, Stream,
// __FlashStringHelper) to get there would be a far bigger fixture than the
// thing it verifies. The ARDUINO-dependent half of the question -- that
// entropy_desktop.cpp stands down and entropy_esp32.cpp stands up when both
// macros are set the way a real board build sets them -- is checked exactly,
// and much more cheaply, by the `esp32-guards` target in the Makefile.
//
// What this does NOT prove: anything about how a real esp32 WiFiClient or a
// real esp_random() behaves. arduino_stub/WiFi.h is an alias onto the
// WiFiS3 stub and arduino_stub/esp_random.h is a fixed-seed xorshift. See
// DEVELOPER.md, "Porting to another board", for what is left to verify on a
// board.
#include "entropy.hpp"
#include "mads_agent.hpp"
#include "wifi_compat.hpp"

#include <esp_random.h>

#include <cstdio>
#include <cstring>

static int g_checks = 0;
static int g_failures = 0;
static void check(bool ok, const char *what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "  FAIL: %s\n", what);
  }
}

#if !defined(ARDUINO_ARCH_ESP32)
#error "test_esp32_compat must be built with -DARDUINO_ARCH_ESP32"
#endif

// Compile-time half of the MAC-order assertion. The runtime half below
// checks that ensure_wifi() actually acts on it.
static_assert(Mads::MAC_IS_REVERSED == false,
              "the esp32 core does not reverse macAddress()");

int main() {
  // --- the entropy backend's radio gate --------------------------------
  // esp_random() is only a true RNG while RF is up, so entropy_init() must
  // refuse to certify the source with the radio down -- and must not latch
  // that refusal, since it is a transient.
  WiFiClass::force_down = true;
  esp_random_stub_stuck() = false;
  check(!Mads::entropy_init(), "entropy_init() fails with the radio down");
  uint8_t scratch[8];
  std::memset(scratch, 0xAB, sizeof(scratch));
  check(!Mads::entropy_fill(scratch, sizeof(scratch)),
        "entropy_fill() fails closed with the radio down");
  check(scratch[0] == 0xAB, "a failed entropy_fill() leaves the buffer alone");

  // --- the dead-source gate --------------------------------------------
  WiFiClass::force_down = false;
  esp_random_stub_stuck() = true;
  check(!Mads::entropy_init(), "entropy_init() rejects a stuck RNG");

  // --- and the healthy path, which is the one that latches -------------
  esp_random_stub_stuck() = false;
  check(Mads::entropy_init(),
        "entropy_init() succeeds once the radio is up and the RNG varies");
  check(Mads::entropy_init(), "a successful entropy_init() is cached");

  uint8_t a[64], b[64];
  check(Mads::entropy_fill(a, sizeof(a)), "entropy_fill() fills 64 bytes");
  check(Mads::entropy_fill(b, sizeof(b)), "entropy_fill() fills again");
  check(std::memcmp(a, b, sizeof(a)) != 0,
        "two draws differ -- the source is not stuck");
  bool all_same = true;
  for (size_t i = 1; i < sizeof(a); ++i)
    if (a[i] != a[0])
      all_same = false;
  check(!all_same, "a single draw is not one repeated byte");

  // --- MAC octet order -------------------------------------------------
  // The stub's macAddress() hands back DE:AD:BE:EF:00:01. On this arch
  // ensure_wifi() must print it in that order; on a Renesas/WiFiS3 build the
  // same bytes would come out reversed as 01:00:EF:BE:AD:DE.
  //
  // begin() is expected to fail here -- there is no broker on 127.0.0.1:9092
  // -- but ensure_wifi() runs first and is what resolves the default
  // agent_id, so the failure is irrelevant to what is being checked.
  Mads::Agent agent;
  check(agent.agent_id()[0] == '\0',
        "agent_id is empty before begin() joins WiFi");
  agent.begin("ssid", "pass", "127.0.0.1", 9092, "probe", "topic", 30);
  std::printf("  default agent_id resolved to %s\n", agent.agent_id());
  check(std::strcmp(agent.agent_id(), "DE:AD:BE:EF:00:01") == 0,
        "agent_id uses the esp32 core's normal MAC octet order");

  // An explicit id must still win, on any arch.
  Mads::Agent named("my_esp32_agent");
  named.begin("ssid", "pass", "127.0.0.1", 9092, "probe", "topic", 30);
  check(std::strcmp(named.agent_id(), "my_esp32_agent") == 0,
        "an explicit agent_id is not overwritten by the MAC");

  std::printf("test_esp32_compat: %d checks, %d failures\n", g_checks,
              g_failures);
  return g_failures ? 1 : 0;
}
