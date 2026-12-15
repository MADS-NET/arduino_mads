# MadsUnoAgent

Turn an **Arduino UNO R4 WiFi** — or an **ESP32 board** such as the Arduino
Nesso N1 — into a first-class agent of the
[MADS](https://github.com/pbosetti/MADS) framework — publishing sensor data
straight to a MADS broker over WiFi, with no host PC in between.

The desktop `Mads::Agent` needs libzmq, zmqpp and libsodium: about 3 MB of
code and several threads, which will never fit a microcontroller — and won't
build for one at any RAM size. This library reimplements just the part of the
ZMTP 3.0 wire protocol MADS actually uses, in about 70 KB of flash.

> **Board support.** Verified on hardware: the UNO R4 WiFi, and the Arduino
> Nesso N1 (ESP32-C6). Other ESP32 boards compile but have not been run. See
> [Boards](#boards).

```cpp
#include <MadsUnoAgent.h>

Mads::Agent agent;
JsonDocument doc;

void setup() {
  agent.begin("my-ssid", "my-password", "192.168.1.10", 9092, "uno_r4", "sensors");
}

void loop() {
  doc.clear();
  doc["a0"] = analogRead(A0);
  agent.publish(doc);            // -> topic "sensors" on the broker
  delay(200);
}
```

**Optionally encrypted.** Point it at a `mads broker --crypto` and it speaks
CurveZMQ — the same X25519 + Salsa20/Poly1305 handshake libzmq uses. See
[Encrypted connections](#encrypted-connections) below. Encryption is off
unless you switch it on at build time, and costs nothing when off.

Internals, measurements and maintenance notes live in
[DEVELOPER.md](DEVELOPER.md).

## Contents

- [Install](#install)
- [Boards](#boards)
- [Publishing](#publishing)
- [Receiving](#receiving)
- [Finding the broker by room](#finding-the-broker-by-room)
- [Per-agent settings](#per-agent-settings)
- [Encrypted connections](#encrypted-connections)
- [How fast can it publish?](#how-fast-can-it-publish)
- [Status LED](#status-led)
- [Troubleshooting](#troubleshooting)
- [What has been tested](#what-has-been-tested)

---

## Install

Not in the Arduino Library Manager index yet, so install by hand.

**Arduino IDE** — either *Sketch → Include Library → Add .ZIP Library…* on a
zip of this repository, or copy the repository into your sketchbook's
`libraries/` folder as `MadsUnoAgent`:

| | |
|---|---|
| macOS | `~/Documents/Arduino/libraries/MadsUnoAgent` |
| Linux | `~/Arduino/libraries/MadsUnoAgent` |
| Windows | `Documents\Arduino\libraries\MadsUnoAgent` |

Restart the IDE, then install **ArduinoJson** (by Benoit Blanchon) from
Library Manager. A manual copy does not pull dependencies in automatically.

**arduino-cli** — point `--library` straight at a working copy:

```sh
arduino-cli core install arduino:renesas_uno
arduino-cli lib install ArduinoJson

arduino-cli compile --fqbn arduino:renesas_uno:unor4wifi \
  --library /path/to/arduino_mads examples/uno_r4_sensor
```

You do not need `#include <ArduinoJson.h>` in your sketch —
`MadsUnoAgent.h` pulls it in.

## Boards

| Board | FQBN | Core | Status |
|---|---|---|---|
| Arduino UNO R4 WiFi | `arduino:renesas_uno:unor4wifi` | `arduino:renesas_uno` | **Verified on hardware** |
| Arduino Nesso N1, other ESP32 | `esp32:esp32:arduino_nesso_n1` | `esp32:esp32` ≥ 3.3.3 | **Nesso N1 verified on hardware**; other ESP32 boards compile only |

For an ESP32 board the only difference is the core and the FQBN:

```sh
arduino-cli core install esp32:esp32
arduino-cli lib install ArduinoJson

arduino-cli compile --fqbn esp32:esp32:arduino_nesso_n1 \
  --library /path/to/arduino_mads examples/minimal_pub
```

The library picks its WiFi stack at compile time
(`src/mads/wifi_compat.hpp`): `<WiFiS3.h>` on the UNO R4, `<WiFi.h>` on an
ESP32. The API it uses out of either is the same, so the port is an include
switch plus two details — MAC octet order, and which hardware RNG backs
encryption.

Your sketch may need two board-level changes, both already made in the
examples:

* **Pins.** The Nesso N1 has no `A0`, and its `LED_BUILTIN` sits on an I/O
  expander that only the `Arduino_Nesso_N1` library can drive.
* **USB serial.** On ESP32 boards whose `Serial` is native USB, every print
  blocks for up to 2 s when the cable is in a computer with no terminal
  open, so a loop that prints slows to a crawl. Add, after `Serial.begin()`:

  ```cpp
  #if ARDUINO_USB_CDC_ON_BOOT
    Serial.setTxTimeoutMs(0);
  #endif
  ```

Several tunables exist purely to work around the UNO R4's WiFi co-processor
and are very likely unnecessary on an ESP32, where the radio is on the same
die and lwIP is on-chip: `set_pub_refresh_interval()` (60 s forced PUB
rebuild), `set_link_check_interval()`, and the WiFi association backoff. They
are left at their UNO R4 defaults because nothing has measured them on an
ESP32 yet; `set_pub_refresh_interval(0)` and `set_link_check_interval(0)`
turn the first two off if you measure that they are not needed.

### A complete Nesso N1 agent

[`examples/nesso_n1_agent`](examples/nesso_n1_agent) turns a Nesso N1 into a
self-contained MADS sensor node:

* **WiFi without credentials in the code**, through
  [NessoWiFiManager](extras/NessoWiFiManager), a reusable library in this
  repository. The board joins the last used of up to 20 saved networks. To
  add one, press the yellow button during the 2 s boot bar (or start with
  none saved) and run the `nesso-wifi` CLI on a computer: it scans over BLE,
  you pick a network and type the password, and it can list or forget the
  saved ones. Saved networks can also be chosen on the display with up/down
  swipes and the yellow button.
* **The broker is found per network**, so nothing is hard-coded and a board
  moved between lab and home finds the right one. Each saved network can
  carry a discovery **room** (see [Finding the broker by
  room](#finding-the-broker-by-room)), an **address** and port, or both: the
  room is tried first, the address is the fallback. `nesso-wifi` asks for
  them when adding a network (the sketch declares them, the CLI stays
  generic) and edits them later: `nesso-wifi --edit <SSID> --set room=lab`.
  `<name>/system` reports which broker was used and how it was found.
* **Agent name**: the board's name, `Nesso-XXXX` (the last two bytes of its
  MAC, as shown on the WiFi setup screen), unless set with
  `nesso-wifi --set name=lab-imu`. It is one setting for the board, not per
  network. It is the agent's `mads.ini` section and the root of its topics.
* **`<name>/sensors`**, 100 Hz by default, up to 400 Hz: accelerometer (`acc`, g)
  and gyroscope (`gyr`, deg/s) as `[x, y, z]` arrays, and raw readings of the
  D1-D3 and Grove pins (`gpio`). Up to 200 Hz each message is one sample. At
  400 Hz each message is a batch, usually 6-8 samples:

  ```json
  {"acc":[[x,y,z],...], "gyr":[[x,y,z],...], "seq":1234, "dt":2.5, "gpio":{...}}
  ```

  Samples come from the IMU's FIFO, spaced by its own clock: sample `i` was
  taken at `(seq + i) * dt` ms after 400 Hz started. A jump in `seq` between
  messages is samples the board had no room for: a stall longer than the
  queue (below) holds, or than the FIFO holds (~0.36 s) with no queue.
  `gpio` is read once per message. The IMU clock runs about 1% fast against
  `millis` on the board tested (404 samples/s), so for long recordings use
  `millis` to correct the time base.
* **`<name>/system`**, up to 1 Hz: battery (voltage, current, charge, capacity,
  time to empty/full, health, charging state, USB power), chip, IMU and
  gauge temperatures, WiFi and memory. `pub` adds the queue: `queue` (size),
  `queue_peak`, `dropped` (samples lost since the size was set) and
  `wifi_sleep`.
* **Sample queue and WiFi sleep**: a WiFi hiccup blocks `publish()` for up to
  ~1.5 s. With a queue (100-1000 samples, picked on the LINK screen) samples
  keep being taken meanwhile and are sent late, each with the `millis` of
  when it was taken; with none (the default) they are lost, as before. The
  board sends about 250 messages/s, so the backlog drains at about 50/s
  above a 200 Hz rate (a 1.5 s stall: ~6 s to catch up). WiFi modem sleep
  (on by default, the ESP32 default) saves power; off, a lost packet is
  recovered sooner, but the drain rate was the same in our tests.
* **Display**: swipe left/right through four screens: sensors, system, MADS
  and LINK. On the first two, swipe up/down to pick that topic's publish rate,
  saved across reboots. The MADS screen shows the agent name, room, broker
  address and how it was found, the topics (in the accent colour when
  `pub_topic` set them), and whether the broker sets the rate. Swiping up on
  the MADS screen lists the rooms heard on the network (3 s of listening),
  with the current one marked: choose one with up/down swipes and the yellow
  button, and it is saved for this WiFi network and the board restarts into
  it. No `nesso-wifi` needed when the WiFi is right but the room is not.
  Rooms whose broker runs `--crypto` are shown but cannot be chosen. The
  screen sleeps after 30 s without a touch or a button press; a touch or the
  yellow button wakes it, without doing anything else. On the two main
  screens the yellow button toggles it. On battery this measured 130 mA with
  the screen on and 97 mA with it off; `<name>/system` reports `sys.screen`.
  The LINK screen shows WiFi sleep and the queue, with how full it is now,
  its peak and the samples dropped: a tap toggles WiFi sleep, up/down picks
  the queue size. Both are saved across reboots.
* **Buzzer**: two rising tones when the broker link comes up, two falling
  ones when it drops.
* **Topic root**: the agent name unless the broker's `mads.ini` gives the
  agent's section a `pub_topic`, e.g. `[Nesso-D948]` / `pub_topic = "lab1"` for
  `lab1/sensors` and `lab1/system`. It is read once per boot, when the
  settings arrive.
* **Rate from the broker**: a `period` (ms) in the same section forces the
  sensors rate to the listed one nearest 1000/period Hz (`period = 7` gives
  100 Hz). The picker then explains instead of changing it, and the rate
  saved on the board is kept for when `period` is gone. `<name>/system`
  reports `pub.period_ms`.
* **Your own inputs**: `user_inputs.cpp` has three empty methods: `begin()`,
  `sensors(msg)` and `system(msg)`. Whatever they add to `msg` goes out with
  that message, with the I2C bus already locked for QWIIC/Grove reads. The
  file has commented examples (a Grove switch, a QWIIC TMP102). `sensors()`
  runs when a message is sent, so with a queue backlog its readings are newer
  than the IMU samples they ride with.

Measured on the board, alongside 1 Hz on `nesso/system`: 99.97 Hz on
`nesso/sensors` at the 100 Hz setting (2999 messages in 30 s, longest interval
15 ms), and 200.2 Hz at 200 Hz (median interval 5 ms, 99% within 8 ms). At 400
Hz: 404 samples/s for 30 s with no gaps in `seq`; a simulated 200 ms stall lost
nothing (caught up in 12-sample batches within ~0.1 s), a 700 ms one lost 134
samples, reported as a `seq` jump. One message per sample tops out near 200
Hz: a sample costs about 4.2 ms, 3 of them in `publish()`.

It needs the `Arduino_Nesso_N1` library and the NessoWiFiManager folder:

```sh
arduino-cli lib install Arduino_Nesso_N1
arduino-cli compile --fqbn esp32:esp32:arduino_nesso_n1 --upload -p <port> \
  --library . --library extras/NessoWiFiManager examples/nesso_n1_agent
```

Building the CLI (C++20, CMake, Ninja) is described in
[NessoWiFiManager's README](extras/NessoWiFiManager/README.md#companion-cli-nesso-wifi).

## Publishing

`publish(JsonDocument&)` adds the standard MADS envelope fields for you —
`agent_id`, `hostname` and `millis` — so your payload arrives looking like
any other MADS agent's:

```json
{"a0":247,"agent_id":"A0:D2:36:45:3A:B4","hostname":"192.168.1.42","millis":12052}
```

`agent_id` defaults to the WiFi MAC; pass your own to the constructor
(`Mads::Agent agent("kiln_1")`) if you prefer. There is no RTC on this board,
so `millis` stands in for the desktop agent's `timecode`/`timestamp`.
`publish(doc, topic, at_ms)` stamps `millis` with `at_ms` instead, for a
reading taken earlier and sent later.

**Size limit.** The serialized JSON, envelope included, must fit in 256 bytes
on the UNO R4 and 1 KB on an ESP32; a bigger document makes `publish()` return
`false`. Build with `-DMADS_PUBLISH_BUF_CAP=<bytes>` to change it.

**Binary blobs** go out as `[topic][json meta][raw bytes]`, streamed straight
from your buffer, so blob size is limited by the link and not by the
library's RAM:

```cpp
uint8_t frame[1024];
JsonDocument meta;
meta["format"] = "adc_u8";
agent.publish(frame, sizeof(frame), meta, "blobs");
```

Payloads are JSON, uncompressed. MsgPack and Snappy are not supported.

## Receiving

Subscribing is optional. Call `connect_sub()` once, `subscribe()` per topic,
then poll from `loop()` — it never blocks for long:

```cpp
agent.subscribe("commands");
agent.connect_sub();
...
char topic[32];
uint8_t payload[256];
size_t len;
if (agent.poll(topic, sizeof(topic), payload, sizeof(payload), len, 20)) {
  // got a message
}
```

> **Note.** `subscribe()` returns `false` if the SUB link is not up yet. The
> topic *is* remembered and sent as soon as the link opens, so this is not an
> error — don't treat it as one.

There is a second gotcha worth knowing: after subscribing, the broker needs a
moment before it starts forwarding to you (ZMQ's "slow joiner"). Anything
published in that window is dropped, not queued. Measured at roughly 1.6–1.8 s
against a local broker, so don't publish once and expect it straight back.

Receiving blobs is not supported; `poll()` handles JSON messages only.

## Finding the broker by room

A `mads broker` advertises itself once a second with a UDP broadcast on port
39092, tagged with a room name (`mads` unless configured otherwise). A board
on the same network segment can find it by room instead of by address:

```cpp
Mads::BrokerInfo broker;
if (Mads::discover_broker("mads", broker)) {      // listens up to 3 s
  agent.begin(ssid, pass, broker.ip, broker.settings_port, "my_agent", "sensors");
}
```

`broker.encrypted` says whether it runs `--crypto`, so needs keys (see below);
`broker.version` is its MADS version, `broker.room` its room. Pass `""` as the
room to take the first broker heard. To see every room on the network:

```cpp
Mads::BrokerInfo found[8];
size_t n = Mads::list_brokers(found, 8);           // listens 3 s
for (size_t i = 0; i < n; ++i) Serial.println(found[i].room);
```
 Broadcasts do not cross routers, so a broker on another subnet
needs its address. The lookup happens once: if the broker later comes back on
a different address, the board keeps the old one until it restarts.

## Per-agent settings

The broker serves your `mads.ini`, and the board reads its own section — so
pin lists and delays live in configuration rather than in code:

```ini
[uno_r4]
ai = [0, 2, 4]
delay = 100
```

```cpp
int period = agent.setting_int("delay", 200);        // 200 if unset
int pins[8];
size_t n = agent.setting_int_array("ai", pins, 8);
char topic[32];
if (agent.setting_string("pub_topic", topic, sizeof(topic))) { /* "lab1" */ }
```

String values are quoted in `mads.ini` (`pub_topic = "lab1"`) and can be up
to 37 characters.

`settings_ok()` tells you whether these have arrived yet. See
`examples/uno_r4_sensor`, which is driven entirely this way.

## Encrypted connections

Against a `mads broker --crypto`, the board can speak CurveZMQ. All three
connections are encrypted, the settings fetch included — there is no
unencrypted bootstrap.

### 1. Generate a key pair, on your PC

```sh
mads --keypair=uno_r4          # writes uno_r4.key (secret) and uno_r4.pub
```

Each file is a single 40-character line.

### 2. Tell the broker about the board

Copy `uno_r4.pub` into the broker's keys directory (`$(mads -p)/etc` by
default), then **restart the broker**. It reads `*.pub` only at startup, and
a broker that missed the restart rejects the board exactly as if the key were
unknown — this is the single most common setup mistake.

While you are there, set `auth_verbose = true` in `mads.ini`'s `[broker]`
section. The broker then logs `granted` or `DENIED` for every attempt, which
is by far the quickest way to see what is wrong.

### 3. Put the keys in your sketch

Copy `examples/crypto_pub/arduino_secrets.h.example` to `arduino_secrets.h`
and paste in the three 40-character lines: your `uno_r4.pub`, your
`uno_r4.key`, and the broker's `broker.pub`.

```cpp
if (!agent.set_crypto(SECRET_CURVE_CLIENT_PUBLIC,
                      SECRET_CURVE_CLIENT_SECRET,
                      SECRET_CURVE_BROKER_PUBLIC)) {
  Serial.println("a key is not valid Z85 -- check for stray spaces or quotes");
  while (true) delay(1000);
}
agent.begin(...);              // as usual, after set_crypto()
```

### 4. Build with encryption enabled

A `#define` in your sketch cannot reach the library, so it has to come from
the build:

```sh
arduino-cli compile --fqbn arduino:renesas_uno:unor4wifi \
  --build-property "build.extra_flags=-DMADS_ENABLE_CURVE" \
  --library /path/to/arduino_mads examples/crypto_pub
```

In the Arduino IDE there is no supported way to pass this, so use
arduino-cli for encrypted builds. (`build_opt.h` does **not** work on this
board's core — see [DEVELOPER.md](DEVELOPER.md).)

`examples/crypto_pub` refuses to run if the flag did not take, rather than
connecting in clear.

### What it costs

| | flash | RAM |
|---|---|---|
| without CURVE | ~70 KB (27%) | ~8.8 KB (27%) |
| with CURVE | ~89 KB (34%) | ~10.7 KB (33%) |

Connecting takes about **180 ms** of extra computation for the handshake
(four X25519 multiplications at ~45 ms each). After that, encryption costs
microseconds per message — see below.

### Two things to know about the keys

**One build is one identity.** The key pair is compiled into the binary, so
flashing the same `arduino_secrets.h` to five boards makes them
indistinguishable to the broker, which allow-lists by public key. Revoking
one revokes all five. If you need per-board identity, generate `uno_r4_01`,
`uno_r4_02`, … and build once per board. A shared fleet identity is a
perfectly reasonable choice — it just should be a choice.

**The secret key is in the binary, in the clear.** `arduino_secrets.h` is
gitignored, but the compiled `.bin` is not protected and the UNO R4's
bootloader is open, so anyone holding the board can read the key off it.
CURVE protects you against someone on the network, not against someone
holding the hardware.

## How fast can it publish?

Measured on hardware, small JSON messages published back-to-back:

| board | plain | encrypted |
|---|---|---|
| UNO R4 WiFi | similar to encrypted | **~40 messages/second** |
| Arduino Nesso N1 | **~430 messages/second** | **~530 messages/second** |

Treat these as ceilings, not operating points. On the Nesso a single
`publish()` normally takes 1.5-2.5 ms but now and then stalls for 100+ ms
(WiFi airtime), and at these rates the 60 s link rebuild loses a few
messages each time (see *Reconnection* under
[Troubleshooting](#troubleshooting)). Encryption costs no
measurable time on either board; on the Nesso the plain-vs-encrypted gap is
run-to-run WiFi variation.

The rest of this section is about the UNO R4, where the interesting part is
where the time goes, because it is not where people expect:

| | |
|---|---|
| building the JSON | 62 µs |
| encrypting it | microseconds |
| **sending it** | **~25 ms** |

**Encryption is not the bottleneck — the WiFi module is.** Every interaction
with it is an SPI round-trip to the on-board ESP32 in the ~10 ms class:
checking whether the link is up costs 9.6 ms on its own. The library packs a
whole publish into a single write and checks liveness at most once a second,
which together took it from 18 to 40 messages/second.

Practical consequences:

* **Publishing blocks `loop()` for ~25 ms.** Budget for it.
* **Don't use `delay()` to pace publishing.** Schedule on `millis()` instead,
  or you pay the delay *and* the publish. `examples/crypto_pub` shows the
  pattern.
* **`Serial.println()` is not free** — about 8 ms for a typical line at
  115200. Printing every message costs you a quarter of your throughput.
* Fewer, larger messages beat many small ones. The cost is per *publish*,
  barely per byte.

Without encryption the numbers are similar: the network dominates either way.

## Status LED

`examples/crypto_pub` drives the built-in LED so you can read the connection
state from across the room. Each pattern repeats every 2 seconds:

| pattern | meaning |
|---|---|
| `#.......` one brief blink | joining WiFi |
| `#.#.....` two blinks | **the configured WiFi network is not on the air** |
| `########` solid | WiFi up, broker not joined |
| `####....` one long pulse | connected, **not** encrypted |
| `##.##...` two pulses | connected and **encrypted** |
| `#.#.#.#.` fast flutter | broker refused the key — see Troubleshooting |
| dark | no power, or the sketch is not running |

Two deliberate choices. "Not connected" blinks rather than staying dark, so
**dark means the board is not running** — the most useful thing one lamp can
tell you. And encrypted versus not differ by *counting* pulses rather than by
brightness or duty cycle, because that is the one distinction where
misreading it matters.

## Troubleshooting

| symptom | likely cause |
|---|---|
| `begin()` fails, LED shows two blinks | the WiFi network is not being broadcast. Phone hotspots sleep when a laptop is attached — open the Personal Hotspot screen to wake it |
| `begin()` fails, WiFi is up, `last_curve_error()` is `none` | the board reached WiFi but not the broker. Check the IP, and check the network does not isolate clients — **guest and hotel WiFi usually does**, which blocks the board from reaching your PC entirely |
| `CurveError::rejected`, LED fluttering | the broker does not know this key. Copy `uno_r4.pub` into its keys directory and **restart the broker** |
| `CurveError::disconnected` | the public and secret keys are not a pair — re-copy both lines |
| `CurveError::greeting` | the broker is not running with `--crypto` |
| `CurveError::mac` | wrong `broker.pub` |
| `set_crypto()` returns false | a key is not valid Z85 — check for stray spaces, quotes or a missing character |
| link stops recovering after a while | see below |
| data arrives (`mads echo` sees it) but the board is absent from `mads top` | expected — this library publishes data but does not send the `agent_event` announcement that `mads top` builds its list from |

`agent.last_curve_error()` is the diagnostic; print it when `begin()` fails.
`examples/crypto_pub` prints a plain-language explanation for each value.

**Reconnection.** The PUB link is rebuilt every 60 s regardless of how
healthy it looks, because on this board a dead one is undetectable: after a
broker restart the WiFi module goes on reporting the socket as connected and
accepting writes, so `publish()` returns true while nothing is delivered.
Rebuilding on a timer is the only reliable defence. It costs one handshake
per minute, and at high publish rates it also loses the few messages in
flight when the old link closes: 1-5 per rebuild at ~530 Hz on a Nesso N1,
with `publish()` reporting all of them as sent. At 5 Hz none were lost.
`set_pub_refresh_interval(0)` disables it if you have a reason to.

**A note on failed-handshake retries.** If the broker refuses the key, retrying is
pointless until a human fixes it, so the interval backs off exponentially to
one attempt a minute (`curve_backoff()` reports it). Ordinary "broker not up
yet" failures are cheap and keep retrying at the normal interval.

**If the board stops responding entirely** — no serial output, and uploads
failing — unplug and replug it. Repeatedly re-entering `WiFi.begin()` (as
happens if a sketch retries a failing connection every second or two) can
leave the WiFi module unresponsive, and the reset button is not always enough
because uploading depends on the running sketch. Back off to about ten
seconds between connection attempts and it does not happen.

## What has been tested

Verified end to end on real hardware — an UNO R4 WiFi against an unmodified
`mads broker` built on full libzmq/zmqpp:

* settings fetch, including per-agent section parsing;
* publishing, decoded correctly by `mads echo`;
* reconnection, by stopping and restarting the broker under a running board
  -- which is how the silent-PUB-failure bug above was found and fixed;
* **encrypted** operation against `mads broker --crypto`: the broker logs
  `granted` for the board's connections, and 562 messages were published in
  164 s with one failure (the one before WiFi came up);
* the hardware random number generator, across power cycles.

Verified against a real broker, but from a desktop build rather than the
board: the SUB/`poll()` path, subscription replay after reconnect, and blob
publishing (including the >255-byte large-frame path).

Finding the broker by room, on a Nesso N1 against `mads broker` v3.0.0: the
board found the broker by room `mads` at the address on its own subnet, fell
back to the stored address when the room was not advertised, and reported no
broker when it had neither. The desktop suite checks the parser against a
captured advertisement and the matching rules (exact room, sender must be the
advertised `ip`). Not tried on the UNO R4.

Not yet exercised on hardware: blob publishing from the board, and the
optional SUB silence watchdog.

**On an Arduino Nesso N1 (ESP32-C6)**, against `mads broker` v3.0.0: settings
fetch, publishing, SUB/`poll()` (40/40 messages received), recovery after a
broker restart including subscription replay, encrypted operation against
`mads broker --crypto` (including recovery after the broker restarts), the
MAC octet order, and the hardware RNG across three boots. Details are in
[DEVELOPER.md](DEVELOPER.md#the-esp32-port-and-what-it-is-worth). The
desktop suite (`make test` in `test/desktop`) also covers the ESP32 compat
layer and entropy backend selection.

---

# License

MIT, see [LICENSE](LICENSE) for details.

# Author

Paolo Bosetti, University of Trento, Italy
