# Desktop test harness for MadsUnoAgent.
#
# Builds src/mads/*.cpp against a POSIX-socket stand-in for WiFiS3.h
# (arduino_stub/), so the library's actual production sources run under
# ASan/UBSan on the desktop instead of against an emulator.
#
# Usage: see README.md. Quick start:
#   ARDUINOJSON_DIR=/path/to/ArduinoJson/src make test
#
# test_crypto_vectors/test_entropy (Phase 2/3) always build with
# MADS_ENABLE_CURVE themselves once their sources exist -- there is nothing
# to test in them otherwise. MADS_ENABLE_CURVE=1 passed to `make` instead
# additionally compiles test_toml_scan/test_zmtp_null (the NULL-mechanism
# library tests) with -DMADS_ENABLE_CURVE, to catch anything in
# mads_agent.cpp/zmtp_session.cpp that only compiles under one of the two
# modes.

CXX ?= g++
STD := -std=c++17
WARN := -Wall -Wextra
SAN := -fsanitize=address,undefined -fno-omit-frame-pointer
OPT := -g -O0

SRC_DIR := ../../src/mads
STUB_DIR := arduino_stub

# ArduinoJson is a real dependency (mads_agent.hpp includes <ArduinoJson.h>).
# Point this at the library's src/ directory (the one containing
# ArduinoJson.h) -- e.g. wherever `arduino-cli lib install ArduinoJson`, or a
# manual clone of https://github.com/bblanchon/ArduinoJson, put it.
ARDUINOJSON_DIR ?=

ifeq ($(ARDUINOJSON_DIR),)
$(warning ARDUINOJSON_DIR is not set -- pass it on the command line, e.g. \
  `make test ARDUINOJSON_DIR=/path/to/ArduinoJson/src`. Falling back to \
  /usr/include/ArduinoJson, which almost certainly does not exist.)
ARDUINOJSON_DIR := /usr/include/ArduinoJson
endif

INCLUDES := -I$(STUB_DIR) -I$(SRC_DIR) -isystem $(ARDUINOJSON_DIR)

ifdef MADS_ENABLE_CURVE
CURVE_DEFS := -DMADS_ENABLE_CURVE
else
CURVE_DEFS :=
endif

CXXFLAGS := $(STD) $(WARN) $(SAN) $(OPT) $(INCLUDES) $(CURVE_DEFS)
LDFLAGS  := $(SAN)

BUILD := build
$(shell mkdir -p $(BUILD))

# ---------------------------------------------------------------------------
# test_toml_scan -- pure unit tests, no Arduino stub, no network.
# ---------------------------------------------------------------------------
TOML_SRCS := test_toml_scan.cpp $(SRC_DIR)/toml_scan.cpp
TOML_BIN  := $(BUILD)/test_toml_scan

DISCOVERY_SRCS := test_discovery.cpp $(SRC_DIR)/discovery.cpp
DISCOVERY_BIN  := $(BUILD)/test_discovery
$(DISCOVERY_BIN): $(DISCOVERY_SRCS) $(SRC_DIR)/discovery.hpp
	$(CXX) $(CXXFLAGS) $(DISCOVERY_SRCS) -o $@ $(LDFLAGS)

$(TOML_BIN): $(TOML_SRCS) $(SRC_DIR)/toml_scan.hpp
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR)/.. $(TOML_SRCS) -o $@ $(LDFLAGS)

# ---------------------------------------------------------------------------
# test_zmtp_null -- live test against a real broker; the binary always
# builds, but skips cleanly at runtime unless MADS_BROKER_HOST is set.
# ---------------------------------------------------------------------------
AGENT_SESSION_SRC := $(wildcard $(SRC_DIR)/zmtp_session.cpp)
ifeq ($(AGENT_SESSION_SRC),)
AGENT_SESSION_SRC := $(SRC_DIR)/zmtp_codec.cpp
endif

ZMTP_SRCS := test_zmtp_null.cpp $(SRC_DIR)/mads_agent.cpp \
             $(SRC_DIR)/toml_scan.cpp $(AGENT_SESSION_SRC) \
             $(STUB_DIR)/WiFiS3.cpp
ZMTP_BIN  := $(BUILD)/test_zmtp_null

# Under MADS_ENABLE_CURVE, zmtp_session.cpp's mechanism branch references
# curve_handshake(), so the CURVE translation units have to be linked in too
# -- otherwise the enabled build fails at link rather than at compile, which
# is a confusing way to find out. Monocypher is C and needs its own step.
ifdef MADS_ENABLE_CURVE
ZMTP_EXTRA_SRCS := $(SRC_DIR)/curve.cpp $(SRC_DIR)/z85.cpp $(SRC_DIR)/crypto/salsa20.cpp \
                   $(SRC_DIR)/crypto/nacl_box.cpp $(SRC_DIR)/entropy_desktop.cpp
ZMTP_EXTRA_OBJS := $(BUILD)/monocypher_unit_zmtp.o
else
ZMTP_EXTRA_SRCS :=
ZMTP_EXTRA_OBJS :=
endif

$(ZMTP_BIN): $(ZMTP_SRCS) $(ZMTP_EXTRA_SRCS)
ifdef MADS_ENABLE_CURVE
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c -o $(BUILD)/monocypher_unit_zmtp.o
endif
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR)/.. -I$(SRC_DIR)/crypto \
	  $(ZMTP_SRCS) $(ZMTP_EXTRA_SRCS) $(ZMTP_EXTRA_OBJS) -o $@ $(LDFLAGS)

# ---------------------------------------------------------------------------
# test_crypto_vectors -- Phase 2, guarded: only built when the crypto/
# sources exist (they are added in Phase 2, kept out of the Phase 0/1 tree).
# ---------------------------------------------------------------------------
CRYPTO_DIR := $(SRC_DIR)/crypto
CRYPTO_TEST_SRC := test_crypto_vectors.cpp
CRYPTO_BIN := $(BUILD)/test_crypto_vectors
HAVE_CRYPTO_TEST := $(wildcard $(CRYPTO_TEST_SRC))

ifneq ($(HAVE_CRYPTO_TEST),)
CRYPTO_SRCS := $(CRYPTO_TEST_SRC) \
               $(CRYPTO_DIR)/salsa20.cpp \
               $(CRYPTO_DIR)/nacl_box.cpp \
               $(CRYPTO_DIR)/monocypher_unit.c

$(CRYPTO_BIN): $(CRYPTO_SRCS)
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -I$(CRYPTO_DIR) \
	  -c test_crypto_vectors.cpp -o $(BUILD)/test_crypto_vectors.o
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -I$(CRYPTO_DIR) \
	  -c $(CRYPTO_DIR)/salsa20.cpp -o $(BUILD)/salsa20.o
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -I$(CRYPTO_DIR) \
	  -c $(CRYPTO_DIR)/nacl_box.cpp -o $(BUILD)/nacl_box.o
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(CRYPTO_DIR)/monocypher_unit.c -o $(BUILD)/monocypher_unit.o
	$(CXX) $(LDFLAGS) $(BUILD)/test_crypto_vectors.o $(BUILD)/salsa20.o \
	  $(BUILD)/nacl_box.o $(BUILD)/monocypher_unit.o -o $(CRYPTO_BIN)
endif

# ---------------------------------------------------------------------------
# test_entropy -- Phase 3, guarded the same way. Two binaries from the same
# source: the real desktop backend (smoke test), and the deterministic test
# hook (its determinism can only be shown by two separate process
# invocations producing the same output -- see the `test` target below and
# test_entropy.cpp's file comment).
# ---------------------------------------------------------------------------
ENTROPY_TEST_SRC := test_entropy.cpp
ENTROPY_BIN := $(BUILD)/test_entropy
ENTROPY_DETERM_BIN := $(BUILD)/test_entropy_deterministic
HAVE_ENTROPY_TEST := $(wildcard $(ENTROPY_TEST_SRC))

ifneq ($(HAVE_ENTROPY_TEST),)
$(ENTROPY_BIN): test_entropy.cpp $(SRC_DIR)/entropy_desktop.cpp $(SRC_DIR)/entropy.hpp
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE \
	  -I$(SRC_DIR) test_entropy.cpp $(SRC_DIR)/entropy_desktop.cpp \
	  -o $@ $(LDFLAGS)

$(ENTROPY_DETERM_BIN): test_entropy.cpp $(SRC_DIR)/entropy_desktop.cpp $(SRC_DIR)/entropy.hpp
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -DMADS_CURVE_TEST_ENTROPY \
	  -I$(SRC_DIR) test_entropy.cpp $(SRC_DIR)/entropy_desktop.cpp \
	  -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# test_curve_handshake -- Phase 4, live against a `mads broker --crypto`.
# Always built with MADS_ENABLE_CURVE (there is nothing to test otherwise),
# and skips cleanly at runtime unless MADS_BROKER_HOST and
# MADS_CURVE_KEYS_DIR are both set.
# ---------------------------------------------------------------------------
CURVE_HS_TEST_SRC := test_curve_handshake.cpp
CURVE_HS_BIN := $(BUILD)/test_curve_handshake
HAVE_CURVE_HS_TEST := $(wildcard $(CURVE_HS_TEST_SRC))

ifneq ($(HAVE_CURVE_HS_TEST),)
CURVE_HS_SRCS := $(CURVE_HS_TEST_SRC) $(SRC_DIR)/curve.cpp \
                 $(SRC_DIR)/z85.cpp $(SRC_DIR)/zmtp_session.cpp $(SRC_DIR)/entropy_desktop.cpp \
                 $(SRC_DIR)/crypto/salsa20.cpp $(SRC_DIR)/crypto/nacl_box.cpp \
                 $(STUB_DIR)/WiFiS3.cpp

$(CURVE_HS_BIN): $(CURVE_HS_SRCS) $(SRC_DIR)/crypto/monocypher_unit.c
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c -o $(BUILD)/monocypher_unit_hs.o
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -I$(SRC_DIR)/.. \
	  -I$(SRC_DIR)/crypto $(CURVE_HS_SRCS) $(BUILD)/monocypher_unit_hs.o \
	  -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# test_curve_golden -- Phase 4 golden vectors. Needs MADS_CURVE_TEST_ENTROPY
# as well as MADS_ENABLE_CURVE (a pinned entropy stream is the only way the
# handshake is byte-reproducible), and talks to a scripted mock broker, so
# it needs no network and always runs.
# ---------------------------------------------------------------------------
CURVE_GOLD_TEST_SRC := test_curve_golden.cpp
CURVE_GOLD_BIN := $(BUILD)/test_curve_golden
HAVE_CURVE_GOLD_TEST := $(wildcard $(CURVE_GOLD_TEST_SRC))

ifneq ($(HAVE_CURVE_GOLD_TEST),)
CURVE_GOLD_SRCS := $(CURVE_GOLD_TEST_SRC) $(SRC_DIR)/curve.cpp \
                   $(SRC_DIR)/z85.cpp $(SRC_DIR)/zmtp_session.cpp $(SRC_DIR)/entropy_desktop.cpp \
                   $(SRC_DIR)/crypto/salsa20.cpp $(SRC_DIR)/crypto/nacl_box.cpp

$(CURVE_GOLD_BIN): $(CURVE_GOLD_SRCS) curve_golden.inc $(SRC_DIR)/crypto/monocypher_unit.c
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c -o $(BUILD)/monocypher_unit_gold.o
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -DMADS_CURVE_TEST_ENTROPY \
	  -I$(SRC_DIR)/.. -I$(SRC_DIR)/crypto $(CURVE_GOLD_SRCS) \
	  $(BUILD)/monocypher_unit_gold.o -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# test_curve_message -- Phase 5 MESSAGE framing, against the scripted peer in
# mock_broker.h. No network, always runs.
# ---------------------------------------------------------------------------
CURVE_MSG_TEST_SRC := test_curve_message.cpp
CURVE_MSG_BIN := $(BUILD)/test_curve_message
HAVE_CURVE_MSG_TEST := $(wildcard $(CURVE_MSG_TEST_SRC))

ifneq ($(HAVE_CURVE_MSG_TEST),)
CURVE_MSG_SRCS := $(CURVE_MSG_TEST_SRC) $(SRC_DIR)/curve.cpp \
                  $(SRC_DIR)/z85.cpp $(SRC_DIR)/zmtp_session.cpp $(SRC_DIR)/entropy_desktop.cpp \
                  $(SRC_DIR)/crypto/salsa20.cpp $(SRC_DIR)/crypto/nacl_box.cpp

$(CURVE_MSG_BIN): $(CURVE_MSG_SRCS) mock_broker.h $(SRC_DIR)/crypto/monocypher_unit.c
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c -o $(BUILD)/monocypher_unit_msg.o
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -I$(SRC_DIR)/.. \
	  -I$(SRC_DIR)/crypto $(CURVE_MSG_SRCS) \
	  $(BUILD)/monocypher_unit_msg.o -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# test_curve_agent -- Phase 6: the Agent-level API and the rejected-handshake
# backoff. Live; skips cleanly without a broker and keys.
# ---------------------------------------------------------------------------
CURVE_AGENT_TEST_SRC := test_curve_agent.cpp
CURVE_AGENT_BIN := $(BUILD)/test_curve_agent
HAVE_CURVE_AGENT_TEST := $(wildcard $(CURVE_AGENT_TEST_SRC))

ifneq ($(HAVE_CURVE_AGENT_TEST),)
CURVE_AGENT_SRCS := $(CURVE_AGENT_TEST_SRC) $(SRC_DIR)/mads_agent.cpp \
                    $(SRC_DIR)/toml_scan.cpp $(SRC_DIR)/zmtp_session.cpp \
                    $(SRC_DIR)/curve.cpp $(SRC_DIR)/z85.cpp \
                    $(SRC_DIR)/entropy_desktop.cpp \
                    $(SRC_DIR)/crypto/salsa20.cpp \
                    $(SRC_DIR)/crypto/nacl_box.cpp $(STUB_DIR)/WiFiS3.cpp

$(CURVE_AGENT_BIN): $(CURVE_AGENT_SRCS) $(SRC_DIR)/crypto/monocypher_unit.c
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c -o $(BUILD)/monocypher_unit_ag.o
	$(CXX) $(CXXFLAGS) -DMADS_ENABLE_CURVE -I$(SRC_DIR)/.. \
	  -I$(SRC_DIR)/crypto $(CURVE_AGENT_SRCS) \
	  $(BUILD)/monocypher_unit_ag.o -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# test_wifi_backoff -- WiFi association rate limiting. Needs no broker: the
# stub simulates the radio being down.
# ---------------------------------------------------------------------------
WIFI_TEST_SRC := test_wifi_backoff.cpp
WIFI_BIN := $(BUILD)/test_wifi_backoff
HAVE_WIFI_TEST := $(wildcard $(WIFI_TEST_SRC))

ifneq ($(HAVE_WIFI_TEST),)
WIFI_SRCS := $(WIFI_TEST_SRC) $(SRC_DIR)/mads_agent.cpp \
             $(SRC_DIR)/toml_scan.cpp $(AGENT_SESSION_SRC) \
             $(STUB_DIR)/WiFiS3.cpp

$(WIFI_BIN): $(WIFI_SRCS) $(ZMTP_EXTRA_SRCS)
ifdef MADS_ENABLE_CURVE
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c -o $(BUILD)/monocypher_unit_wifi.o
endif
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR)/.. -I$(SRC_DIR)/crypto \
	  $(WIFI_SRCS) $(ZMTP_EXTRA_SRCS) \
	  $(if $(MADS_ENABLE_CURVE),$(BUILD)/monocypher_unit_wifi.o) \
	  -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# test_esp32_compat -- the ESP32 target of the port (Arduino Nesso N1 and
# friends). Built with -DARDUINO -DARDUINO_ARCH_ESP32, so wifi_compat.hpp
# takes its <WiFi.h> branch (arduino_stub/WiFi.h) and entropy_esp32.cpp is
# the entropy backend -- entropy_desktop.cpp is #if'd out by -DARDUINO, so a
# mistake in either guard surfaces here as an undefined reference or a
# duplicate definition instead of silently.
#
# Always built with MADS_ENABLE_CURVE regardless of the make-level flag: the
# entropy backend is the substantial part of the port and does not exist
# without it.
#
# ARDUINO itself is NOT defined here -- see the comment at the top of
# test_esp32_compat.cpp. The `esp32-guards` target below covers what that
# costs.
# ---------------------------------------------------------------------------
ESP32_TEST_SRC := test_esp32_compat.cpp
ESP32_BIN := $(BUILD)/test_esp32_compat
HAVE_ESP32_TEST := $(wildcard $(ESP32_TEST_SRC))

ifneq ($(HAVE_ESP32_TEST),)
ESP32_DEFS := -DARDUINO_ARCH_ESP32 -DMADS_ENABLE_CURVE
ESP32_SRCS := $(ESP32_TEST_SRC) $(SRC_DIR)/mads_agent.cpp \
              $(SRC_DIR)/toml_scan.cpp $(SRC_DIR)/zmtp_session.cpp \
              $(SRC_DIR)/curve.cpp $(SRC_DIR)/z85.cpp \
              $(SRC_DIR)/entropy_esp32.cpp \
              $(SRC_DIR)/crypto/salsa20.cpp \
              $(SRC_DIR)/crypto/nacl_box.cpp $(STUB_DIR)/WiFiS3.cpp

$(ESP32_BIN): $(ESP32_SRCS) $(SRC_DIR)/wifi_compat.hpp \
              $(STUB_DIR)/WiFi.h $(STUB_DIR)/esp_random.h \
              $(SRC_DIR)/crypto/monocypher_unit.c
	$(CC) -std=c99 -Wall -O0 -g $(SAN) -DMADS_ENABLE_CURVE \
	  -c $(SRC_DIR)/crypto/monocypher_unit.c \
	  -o $(BUILD)/monocypher_unit_esp32.o
	$(CXX) $(STD) $(WARN) $(SAN) $(OPT) $(INCLUDES) $(ESP32_DEFS) \
	  -I$(SRC_DIR)/.. -I$(SRC_DIR)/crypto $(ESP32_SRCS) \
	  $(BUILD)/monocypher_unit_esp32.o -o $@ $(LDFLAGS)
endif

# ---------------------------------------------------------------------------
# Top-level targets
# ---------------------------------------------------------------------------
.PHONY: all test clean stackreport stackreport-arm esp32-guards

# Guard matrix: which entropy backend each target actually selects, asked of
# the object files via nm. Needs no ArduinoJson and no linking, so it is
# cheap and runs as part of `make test`.
esp32-guards:
	@bash ./esp32_guards.sh $(CXX)

all: $(TOML_BIN) $(DISCOVERY_BIN) $(ZMTP_BIN) $(if $(HAVE_WIFI_TEST),$(WIFI_BIN)) $(if $(HAVE_CRYPTO_TEST),$(CRYPTO_BIN)) $(if $(HAVE_ENTROPY_TEST),$(ENTROPY_BIN) $(ENTROPY_DETERM_BIN)) $(if $(HAVE_CURVE_HS_TEST),$(CURVE_HS_BIN)) $(if $(HAVE_CURVE_GOLD_TEST),$(CURVE_GOLD_BIN)) $(if $(HAVE_CURVE_MSG_TEST),$(CURVE_MSG_BIN)) $(if $(HAVE_CURVE_AGENT_TEST),$(CURVE_AGENT_BIN)) $(if $(HAVE_ESP32_TEST),$(ESP32_BIN))

test: all
	@echo "--- test_toml_scan ---"
	$(TOML_BIN)
	@echo "--- test_discovery ---"
	$(DISCOVERY_BIN)
	@echo "--- test_zmtp_null ---"
	$(ZMTP_BIN)
ifneq ($(HAVE_WIFI_TEST),)
	@echo "--- test_wifi_backoff ---"
	$(WIFI_BIN)
endif
ifneq ($(HAVE_CRYPTO_TEST),)
	@echo "--- test_crypto_vectors ---"
	$(CRYPTO_BIN)
endif
ifneq ($(HAVE_CURVE_MSG_TEST),)
	@echo "--- test_curve_message ---"
	$(CURVE_MSG_BIN)
endif
ifneq ($(HAVE_CURVE_GOLD_TEST),)
	@echo "--- test_curve_golden ---"
	$(CURVE_GOLD_BIN)
endif
ifneq ($(HAVE_CURVE_HS_TEST),)
	@echo "--- test_curve_handshake ---"
	$(CURVE_HS_BIN)
endif
ifneq ($(HAVE_CURVE_AGENT_TEST),)
	@echo "--- test_curve_agent ---"
	$(CURVE_AGENT_BIN)
endif
ifneq ($(HAVE_ESP32_TEST),)
	@echo "--- test_esp32_compat (ESP32 target: compat layer + entropy backend) ---"
	$(ESP32_BIN)
	@echo "--- esp32_guards (entropy backend selection, all targets) ---"
	@bash ./esp32_guards.sh $(CXX)
endif
ifneq ($(HAVE_ENTROPY_TEST),)
	@echo "--- test_entropy (desktop backend smoke test) ---"
	$(ENTROPY_BIN)
	@echo "--- test_entropy_deterministic (two independent process runs must match) ---"
	$(ENTROPY_DETERM_BIN) > $(BUILD)/entropy_run1.hex
	$(ENTROPY_DETERM_BIN) > $(BUILD)/entropy_run2.hex
	@if diff -q $(BUILD)/entropy_run1.hex $(BUILD)/entropy_run2.hex >/dev/null; then \
	  echo "test_entropy_deterministic: PASSED ($$(cat $(BUILD)/entropy_run1.hex))"; \
	else \
	  echo "test_entropy_deterministic: FAILED -- two runs produced different output"; \
	  exit 1; \
	fi
endif

# ---------------------------------------------------------------------------
# stackreport -- deepest call-chain stack usage through the library sources,
# via -fstack-usage + a call-graph walk (see stackreport.py). Needed from
# Phase 3 onward (entropy backends) and mandatory once curve_handshake exists
# (Phase 4+, out of this pass's scope) to prove the 512-byte budget in
# DEVELOPER.md, Stack.
# ---------------------------------------------------------------------------
# C sources are included deliberately: Monocypher is C, and omitting it made
# the report silently miss the deepest frame in the whole handshake.
STACKREPORT_SRCS := $(wildcard $(SRC_DIR)/*.cpp) $(wildcard $(SRC_DIR)/crypto/*.cpp)
STACKREPORT_CSRCS := $(wildcard $(SRC_DIR)/crypto/*.c)
STACKREPORT_BUILD := $(BUILD)/stackreport

# -O0 -fno-inline, matching stackreport.py's docstring: this target is for
# seeing call-graph *structure*, not for board budgeting. Use
# `stackreport-arm` for numbers to actually budget against.
stackreport:
	@mkdir -p $(STACKREPORT_BUILD)
	@for f in $(STACKREPORT_SRCS); do \
	  base=$$(basename $$f .cpp); \
	  $(CXX) $(STD) $(WARN) -O0 -fno-inline -fstack-usage -DMADS_ENABLE_CURVE \
	    $(INCLUDES) -I$(SRC_DIR)/.. -I$(SRC_DIR)/crypto \
	    -c $$f -o $(STACKREPORT_BUILD)/$$base.o \
	    2>/dev/null || true; \
	  mv -f $$base.su $(STACKREPORT_BUILD)/ 2>/dev/null || true; \
	done
	@for f in $(STACKREPORT_CSRCS); do \
	  base=$$(basename $$f .c); \
	  $(CC) -std=c99 $(WARN) -O0 -fno-inline -fstack-usage -DMADS_ENABLE_CURVE \
	    -I$(SRC_DIR)/crypto -c $$f -o $(STACKREPORT_BUILD)/$$base.o \
	    2>/dev/null || true; \
	  mv -f $$base.su $(STACKREPORT_BUILD)/ 2>/dev/null || true; \
	done
	@python3 stackreport.py $(STACKREPORT_BUILD)

# ---------------------------------------------------------------------------
# stackreport-arm -- the numbers that actually mean something for the board.
#
# Same sources, but built with the UNO R4 WiFi's real toolchain and real
# flags (arm-none-eabi-gcc 7-2017q4, -Os, cortex-m4 hard-float), taken from
# renesas_uno 1.6.0's platform.txt/boards.txt. The host `stackreport` target
# is x86-64 at -O0 and its frame sizes do not transfer.
#
# Scope is deliberately the crypto sources only: they are freestanding, while
# mads_agent.cpp pulls in WiFiS3.h and ArduinoJson, which only exist inside a
# full Arduino build. That is enough for what this is needed for -- sizing
# X25519 and the NaCl box layer against DEVELOPER.md, Stack.
# ---------------------------------------------------------------------------
ARM_TOOLCHAIN ?= $(HOME)/Library/Arduino15/packages/arduino/tools/arm-none-eabi-gcc/7-2017q4/bin
ARM_PREFIX := $(ARM_TOOLCHAIN)/arm-none-eabi-
ARM_MCU := -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16
ARM_COMMON := -Os -g3 -nostdlib -ffunction-sections -fdata-sections \
              -fsigned-char -fno-builtin -fmessage-length=0 \
              -fstack-usage -DMADS_ENABLE_CURVE
STACKREPORT_ARM_BUILD := $(BUILD)/stackreport-arm

stackreport-arm:
	@if [ ! -x "$(ARM_PREFIX)gcc" ]; then \
	  echo "stackreport-arm: $(ARM_PREFIX)gcc not found."; \
	  echo "  Install the UNO R4 core (arduino-cli core install arduino:renesas_uno),"; \
	  echo "  or pass ARM_TOOLCHAIN=/path/to/arm-none-eabi/bin."; \
	  exit 1; \
	fi
	@mkdir -p $(STACKREPORT_ARM_BUILD)
	@for f in $(wildcard $(SRC_DIR)/crypto/*.cpp) $(wildcard $(SRC_DIR)/curve.cpp); do \
	  base=$$(basename $$f .cpp); \
	  $(ARM_PREFIX)g++ -std=gnu++17 -fno-rtti -fno-exceptions $(ARM_MCU) \
	    $(ARM_COMMON) -I$(SRC_DIR)/crypto -I$(SRC_DIR) \
	    -c $$f -o $(STACKREPORT_ARM_BUILD)/$$base.o || exit 1; \
	  mv -f $$base.su $(STACKREPORT_ARM_BUILD)/ 2>/dev/null || true; \
	done
	@for f in $(STACKREPORT_CSRCS); do \
	  base=$$(basename $$f .c); \
	  $(ARM_PREFIX)gcc -std=gnu11 $(ARM_MCU) \
	    $(ARM_COMMON) -I$(SRC_DIR)/crypto \
	    -c $$f -o $(STACKREPORT_ARM_BUILD)/$$base.o || exit 1; \
	  mv -f $$base.su $(STACKREPORT_ARM_BUILD)/ 2>/dev/null || true; \
	done
	@OBJDUMP=$(ARM_PREFIX)objdump CXXFILT=$(ARM_PREFIX)c++filt \
	  python3 stackreport.py $(STACKREPORT_ARM_BUILD)

clean:
	rm -rf $(BUILD) *.su
