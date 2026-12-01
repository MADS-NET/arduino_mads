#pragma once
// Entropy source interface for CURVE's transient keypair and vouch nonce.
// DEVELOPER.md, CURVE invariant 1: entropy_fill() returning false MUST
// be fatal to any caller -- there is no fallback to random()/micros()/
// analogRead(). A weak transient key destroys forward secrecy silently.
//
// Three backends implement this, selected by the board macros the Arduino
// build vs. the desktop build define (entropy_ra4m1.cpp for the UNO R4's
// SCE TRNG, entropy_esp32.cpp for the ESP32's hardware RNG,
// entropy_desktop.cpp for /dev/urandom -- each is guarded so only one is
// ever compiled for a given target, and all three compile to nothing at all
// when MADS_ENABLE_CURVE is undefined).
#ifdef MADS_ENABLE_CURVE
#include <cstddef>
#include <cstdint>

namespace Mads {

/// One-time bring-up: on the UNO R4, initialises the SCE TRNG and runs a
/// crude health check on its first output; on an ESP32, checks the radio is
/// up (its RNG is only a true RNG while RF is running) and runs the same
/// health check; on the desktop, opens /dev/urandom. Safe to call more than
/// once -- a success is cached and returned again. Returns false if no
/// usable source exists.
bool entropy_init();

/// Fills `out` with `n` bytes of entropy. Calls entropy_init() itself if
/// it has not run yet. Returns false if the source is unavailable or
/// failed its health check -- callers MUST fail closed, per the
/// non-negotiable above.
bool entropy_fill(uint8_t *out, size_t n);

#ifdef MADS_CURVE_TEST_ENTROPY
/// Test-only: rewinds the deterministic stream to its fixed seed. Exists so
/// each golden vector is independent -- without it the second handshake in a
/// process continues the first one's stream, and re-recording one vector
/// would cascade into the others. Never present in a board build: the whole
/// MADS_CURVE_TEST_ENTROPY path carries an #error tripwire against ARDUINO
/// (entropy_desktop.cpp).
void entropy_test_reset();
#endif

} // namespace Mads
#endif // MADS_ENABLE_CURVE
