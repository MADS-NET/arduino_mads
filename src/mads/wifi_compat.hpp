#pragma once
// Picks the board's WiFi stack, and states the one behavioural difference
// between the supported stacks that this library actually depends on.
//
// Everything layered above this header -- zmtp_session, curve, toml_scan, the
// MADS envelope, all of crypto/ -- is plain C++ over <cstdint>/<cstring> with
// no Arduino API at all. WifiTransport and Agent::ensure_wifi() are the only
// two places in the library that touch a board's WiFi library, which is why
// adding a platform is a small change rather than a rewrite. See DEVELOPER.md,
// "Porting to another board".
//
// Three targets, exactly one of which is ever live:
//
//   ARDUINO_ARCH_ESP32    Espressif's esp32 core: the Arduino Nesso N1
//                         (ESP32-C6, FQBN esp32:esp32:arduino_nesso_n1) and
//                         every other ESP32 board. <WiFi.h>.
//   ARDUINO_ARCH_RENESAS  arduino:renesas_uno: the UNO R4 WiFi, this
//                         library's original and only hardware-verified
//                         target. <WiFiS3.h>.
//   neither               The desktop test build, which puts a POSIX-socket
//                         stand-in for WiFiS3.h on the include path
//                         (test/desktop/arduino_stub/).
//
// The API surface the library uses is identical across the two board stacks
// -- WiFi.begin/status/localIP/macAddress, WL_CONNECTED, and WiFiClient's
// connect/connected/stop/write/read/available -- so the include is the whole
// of the difference, bar MAC_IS_REVERSED below.

#if defined(ARDUINO_ARCH_ESP32)
#include <WiFi.h>
#else
#include <WiFiS3.h>
#endif

namespace Mads {

/**
 * True when the platform's WiFi.macAddress() fills the array in reverse
 * octet order, so mac[5] holds the *first* octet of the printed address.
 *
 * Every WiFi library Arduino itself maintains does this -- WiFi, WiFi101,
 * WiFiNINA, the mbed core's, and WiFiS3 (see arduino/ArduinoCore-renesas
 * PR #184) -- and Agent::ensure_wifi() has to undo it so the default
 * agent_id matches the address printed on the board. Espressif's esp32 core
 * is not one of those libraries: it returns esp_wifi_get_mac()'s buffer
 * unchanged, in normal order, so there is nothing to undo there.
 *
 * NOT VERIFIED ON ESP32 HARDWARE. The esp32 value is taken from the fact
 * that the reversal is a property of Arduino's own libraries rather than of
 * the Arduino WiFi API, not from a board. If an esp32 agent_id comes out
 * backwards, this constant is the single thing to flip.
 */
#if defined(ARDUINO_ARCH_ESP32)
inline constexpr bool MAC_IS_REVERSED = false;
#else
inline constexpr bool MAC_IS_REVERSED = true;
#endif

} // namespace Mads
