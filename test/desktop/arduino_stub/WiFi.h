// Desktop test fixture standing in for the esp32 core's <WiFi.h>.
//
// wifi_compat.hpp includes <WiFi.h> under ARDUINO_ARCH_ESP32 and <WiFiS3.h>
// otherwise. The surface this library uses out of either one is identical
// (WiFi.begin/status/localIP/macAddress, WL_CONNECTED, and WiFiClient's
// connect/connected/stop/write/read/available), so rather than keep two
// near-identical stubs in sync this is a one-line alias onto the WiFiS3 one
// -- including its begin_calls/force_down test hooks.
//
// What the esp32 target of the desktop suite therefore proves: that the
// compat layer's branch selection compiles, that MAC_IS_REVERSED flips, and
// that entropy_esp32.cpp is the backend that gets linked. What it cannot
// prove is how a real esp32 WiFiClient behaves in the corners the library
// leans on -- see DEVELOPER.md, "Porting to another board".
#pragma once
#include "WiFiS3.h"
