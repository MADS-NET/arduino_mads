#include "entropy.hpp"

// Board backend: the ESP32's hardware RNG, via esp_fill_random() from
// ESP-IDF's esp_random.h (bundled with the esp32 Arduino core, so there is
// nothing to declare by hand the way entropy_ra4m1.cpp has to).
//
// This is not a one-line wrapper, for one reason: esp_random() is only a
// *true* RNG while an RF subsystem is running. With WiFi and Bluetooth both
// off it degrades to a PRNG seeded at boot -- which would cost CURVE its
// forward secrecy silently, exactly the failure entropy.hpp's invariant 1
// exists to prevent. So entropy_init() refuses to certify the source until
// the radio is actually associated.
//
// That gate is belt-and-braces rather than load-bearing: this library can't
// reach a CURVE handshake with the radio off anyway, because begin() and both
// ensure_*_link() paths call ensure_wifi() (which blocks until WL_CONNECTED
// and a DHCP address) before any handshake, and curve_handshake() is the only
// caller of entropy_fill(). Checking WiFi.status() here rather than trusting
// that ordering to stay true is the cheaper half of the bargain.
//
// Guarded off on every other target, so exactly one of the three backends
// (this, entropy_ra4m1.cpp, entropy_desktop.cpp) ever provides
// Mads::entropy_init/entropy_fill, and all three compile to nothing at all
// when MADS_ENABLE_CURVE is undefined.
//
// NOT YET VERIFIED ON HARDWARE -- no ESP32 board has run this. See
// DEVELOPER.md, "Porting to another board".
#if defined(MADS_ENABLE_CURVE) && defined(ARDUINO_ARCH_ESP32)

#include "wifi_compat.hpp"
#include <cstring>
#include <esp_random.h>

namespace Mads {

namespace {

// Only success is latched. entropy.hpp says the result is cached, and for
// the RA4M1 backend caching the failure too is right -- a dead SCE stays
// dead. Here the commonest "failure" is just "the radio hasn't joined yet",
// which a later call may well find resolved, so latching it would wedge
// CURVE for the rest of the boot over a transient.
bool g_healthy = false;

} // namespace

bool entropy_init() {
  if (g_healthy)
    return true;

  // See the file comment: no RF, no entropy. Not a permanent verdict.
  if (WiFi.status() != WL_CONNECTED)
    return false;

  // The same crude dead-source gate the RA4M1 backend applies: draw 64 bytes
  // as four 16-byte blocks and reject a wholly constant draw or any block
  // that repeats the one before it. A bring-up check for a source that is
  // broken or stuck, not a statistical test -- it would not notice a weak
  // but varying stream, and is not meant to.
  uint8_t blocks[4][16];
  for (auto &b : blocks)
    esp_fill_random(b, sizeof(b));

  bool all_zero = true, all_ff = true;
  for (auto &b : blocks) {
    for (uint8_t byte : b) {
      if (byte != 0x00)
        all_zero = false;
      if (byte != 0xFF)
        all_ff = false;
    }
  }
  if (all_zero || all_ff)
    return false;

  for (int i = 1; i < 4; ++i) {
    if (memcmp(blocks[i], blocks[i - 1], 16) == 0)
      return false;
  }

  g_healthy = true;
  return true;
}

bool entropy_fill(uint8_t *out, size_t n) {
  if (!g_healthy && !entropy_init())
    return false;
  // esp_fill_random() cannot fail or short-fill: it is a void function over
  // the whole buffer. There is no mid-stream failure to guard against the
  // way the RA4M1's per-block FSP call needs.
  esp_fill_random(out, n);
  return true;
}

} // namespace Mads

#endif // MADS_ENABLE_CURVE && ARDUINO_ARCH_ESP32
