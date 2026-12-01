#!/usr/bin/env bash
# Which entropy backend does a given target actually get?
#
# entropy.hpp promises that exactly one of the three backends ever provides
# Mads::entropy_init/entropy_fill, and that all three vanish entirely when
# MADS_ENABLE_CURVE is off. Both are enforced only by #if guards spread over
# three files, keyed on macros (ARDUINO, ARDUINO_ARCH_ESP32,
# ARDUINO_ARCH_RENESAS) that no desktop build sets the way a board build
# does. Get one wrong and nothing complains until a board build fails to
# link -- or, worse, links the wrong source of "randomness".
#
# So: compile each backend under each target's real macro set and ask the
# object files, via nm, who defined the symbols. This is the only check in
# the suite that covers the ARDUINO-defined case, because
# test_esp32_compat.cpp cannot define ARDUINO (ArduinoJson pulls in
# <Arduino.h> when it is set -- see that file's header comment).
#
# Usage:  test/desktop/esp32_guards.sh [CXX]
# Exit:   0 if every target selects exactly the expected backend.
set -u

CXX="${1:-${CXX:-g++}}"
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC_DIR="$HERE/../../src/mads"
STUB_DIR="$HERE/arduino_stub"
OUT="$HERE/build/guards"
mkdir -p "$OUT"

BACKENDS="entropy_esp32 entropy_ra4m1 entropy_desktop"
fail=0

# expect <label> <expected-backends> <macros...>
expect() {
  local label="$1" expected="$2"
  shift 2
  local found="" f
  for f in $BACKENDS; do
    if ! "$CXX" -std=c++17 -Wall -Wextra -I"$STUB_DIR" -I"$SRC_DIR" "$@" \
         -c "$SRC_DIR/$f.cpp" -o "$OUT/$f.o" 2>"$OUT/$f.err"; then
      printf '  FAIL  %-28s %s.cpp did not compile:\n' "$label" "$f"
      sed 's/^/          /' "$OUT/$f.err" >&2
      fail=1
      return
    fi
    if nm -C --defined-only "$OUT/$f.o" 2>/dev/null |
         grep -q 'Mads::entropy_fill'; then
      found="$found $f"
    fi
  done
  found="$(echo $found)" # squeeze leading/duplicate spaces
  if [ "$found" = "$expected" ]; then
    printf '  PASS  %-28s -> %s\n' "$label" "${expected:-(no backend, as intended)}"
  else
    printf '  FAIL  %-28s -> expected %s, got %s\n' "$label" \
      "'${expected:-(none)}'" "'${found:-(none)}'"
    fail=1
  fi
}

echo "entropy backend selection by target:"

# A real esp32 board build: the Arduino builder defines both ARDUINO and the
# arch macro. This is the case the port adds, and the one no other test
# reaches.
expect "esp32 board, CURVE on" "entropy_esp32" \
  -DARDUINO=10607 -DARDUINO_ARCH_ESP32 -DMADS_ENABLE_CURVE

# The original target, which must not have changed.
expect "UNO R4 board, CURVE on" "entropy_ra4m1" \
  -DARDUINO=10607 -DARDUINO_ARCH_RENESAS -DMADS_ENABLE_CURVE

# The desktop test build: no ARDUINO, no arch macro.
expect "desktop, CURVE on" "entropy_desktop" -DMADS_ENABLE_CURVE

# And the property the whole MADS_ENABLE_CURVE guard exists for: with CURVE
# off there is no entropy code in the build at all, on any target.
expect "esp32 board, CURVE off" "" -DARDUINO=10607 -DARDUINO_ARCH_ESP32
expect "UNO R4 board, CURVE off" "" -DARDUINO=10607 -DARDUINO_ARCH_RENESAS
expect "desktop, CURVE off" ""

echo
if [ "$fail" -eq 0 ]; then
  echo "esp32_guards: PASS -- every target selects exactly one backend."
else
  echo "esp32_guards: FAIL -- see above."
fi
exit "$fail"
