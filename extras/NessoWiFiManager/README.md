# NessoWiFiManager

An Arduino library for the Arduino Nesso N1 (ESP32-C6) that gets a sketch onto
WiFi. It keeps up to 20 saved networks in flash, joins the most recently used
one at boot, and otherwise shows a setup screen where you pick a saved network
on the display or send a new one over Bluetooth LE with the companion
`nesso-wifi` command-line tool. It also provides `NessoGestures`, which turns
the touch panel into taps and swipes.

```cpp
#include <NessoWiFiManager.h>

NessoDisplay display;
NessoTouch touch;
NessoWiFiManager wifi(display, touch);

void setup() {
  Serial.begin(115200);
  display.begin();
  display.setRotation(1);
  touch.begin();
  wifi.begin(); // boot window, saved networks or BLE setup; returns connected

  display.fillScreen(TFT_BLACK);
  display.setFont(&fonts::FreeSansBold9pt7b);
  display.drawString(wifi.ssid(), 8, 30);
  display.drawString(WiFi.localIP().toString(), 8, 60);
}

void loop() {}
```

The full example is `examples/connect/connect.ino`.

## Install

Requirements:

* the `esp32` Arduino core, version 3.3.3 or later;
* from the Library Manager: `Arduino_Nesso_N1` (it pulls in `M5GFX` and
  `Arduino_BMI270_BMM150`) and `ArduinoJson`.

This folder is a library. Copy it to the `libraries/` folder of your sketchbook,
or leave it where it is and pass `--library` to arduino-cli:

```sh
arduino-cli compile --fqbn esp32:esp32:arduino_nesso_n1 \
  --library extras/NessoWiFiManager extras/NessoWiFiManager/examples/connect
```

To flash a new Nesso board:

```sh
arduino-cli compile --fqbn esp32:esp32:arduino_nesso_n1 --upload -p /dev/cu.usbmodem1101 \
  --library . --library extras/NessoWiFiManager examples/nesso_n1_agent
```

## Behaviour at boot

`begin()` blocks until WiFi is connected.

1. No saved networks: go straight to setup mode.
2. Otherwise show a boot window (2 s by default) with a progress bar and the
   name of the network about to be joined. If the confirm button is pressed
   inside the window, go to setup mode. A button already held at power-up
   counts.
3. If the window passes, join the most recent saved network.
4. If that fails, scan and try the other saved networks that are on the air,
   most recent first.
5. If none works, go to setup mode with the message "Saved networks
   unreachable".

Setup mode has no timeout. It shows the saved networks, the device's BLE name
at the top right, and a status line, and does two things at once:

* On the display, swiping up or down moves the highlight one row that way
  (stopping at the ends), and the next button moves it down (wrapping around).
  The confirm button joins the highlighted network. The list shows 4 rows and
  scrolls to follow the highlight.
* Over BLE, `nesso-wifi` can ask the device to scan and then send new
  credentials (see the protocol below).

The first join that succeeds wins. The network is saved (and moved to the
front), BLE is shut down and its RAM is released, and `begin()` returns. A
failed join leaves setup mode running, with the reason on the status line.
After a join from BLE, the device waits 1 s so the client sees the result.

Each join attempt gives up after 15 s, or sooner if the core reports that the
network is not found or the password was refused. Change it with
`set_connect_timeout()`. When `begin()` returns, WiFi auto-reconnect is
enabled.

## Storage

Saved networks live in NVS, the ESP32's EEPROM emulation, through `Preferences`,
namespace `nessowifi`: one record per network (`s0`..`s19`: SSID, password,
settings) plus `order`, the records most recently used first. Joining a network
rewrites only `order`, and nothing at all when it is already first. The core's
own credential storage is switched off (`WiFi.persistent(false)`).

* At most 20 networks, most recently used first.
* A successful join moves that network to the front. Re-sending a known SSID
  updates its password.
* A 21st new network evicts the least recently used one.
* Only networks that connected successfully are saved.
* Passwords are stored in plain text unless flash encryption is enabled.
* `forget(ssid)` removes one network, `forget_all()` erases everything; the
  `nesso-wifi` CLI can do both over BLE in setup mode.

## Per-network settings

A sketch can store its own configuration with each network, for example the
address of a server that differs between the lab and home. It declares the
keys before `begin()`:

```cpp
wifi.add_setting("address", "Server address", "", true);  // required
wifi.add_setting("port", "Server port", "9092");            // optional
wifi.begin();
const char *host = wifi.setting("address");  // for the network joined
uint16_t port = atoi(wifi.setting("port"));
```

The library never interprets them: values are strings, at most 63 bytes, and
at most 255 bytes of JSON per network. `nesso-wifi` reads the declarations from
the device, asks for each one when adding a network (offering the stored value
or the default, and insisting on a value for the required ones), and can edit
them later without the password. An optional setting may be left empty. A network picked on
the display keeps the settings stored with it; a key with nothing stored
returns its default.

## Device-wide settings

A setting that belongs to the board rather than to a network, such as its
name on a server, is declared with `add_device_setting()`. It has one value
whatever the network, is never required, and `nesso-wifi --set KEY=VALUE`
edits it without naming an SSID:

```cpp
wifi.add_device_setting("name", "Agent name", wifi.device_name());
wifi.begin();
const char *name = wifi.setting("name"); // "Nesso-XXXX" until one is set
```

Device-wide settings are stored in their own `Preferences` namespace,
`nessodevice` (key `settings`, the same JSON as a network's), so
`forget_all()` keeps them. They share the 8 declaration slots and the key
space with the per-network ones.

## API reference

Defaults: KEY1 (the yellow button) confirms, KEY2 moves the highlight; change
them with `set_buttons()`. The display must be begun and set to
`setRotation(1)` before `begin()`, and the touch begun.

### NessoWiFiManager

| Member | Description |
| --- | --- |
| `NessoWiFiManager(lgfx::LGFX_Device &display, NessoTouch &touch)` | Constructor. |
| `void begin()` | Runs the flow above; returns once connected. |
| `const char *ssid() const` | SSID of the network in use. |
| `const char *password() const` | Its password. |
| `const char *device_name() const` | BLE name, `Nesso-XXXX`; valid from construction, so it can be a setting's fallback. |
| `size_t count() const` | Number of saved networks. |
| `const Network &network(size_t i) const` | Saved network `i`, 0 = most recent. |
| `bool forget(const char *ssid)` | Removes one saved network; `false` if it was not saved. |
| `void forget_all()` | Erases all saved networks. |
| `void set_buttons(ExpanderPin confirm, ExpanderPin next)` | Choose the two buttons. |
| `void set_boot_window(uint32_t ms)` | Boot window length, default 2000. |
| `void set_connect_timeout(uint32_t ms)` | Per-attempt timeout, default 15000. |
| `bool add_setting(const char *key, const char *label, const char *fallback = "", bool required = false)` | Declares a per-network setting (before `begin()`); `nesso-wifi` refuses an empty value for a required one. Fails past 8 settings, for an empty key or one over 15 bytes, or if the list would not fit one BLE read. The strings must outlive the object. |
| `bool add_device_setting(const char *key, const char *label, const char *fallback = "")` | Declares a device-wide setting (before `begin()`), with the same limits as `add_setting()`. |
| `const char *setting(const char *key) const` | The value for the network in use (device-wide: for the board), else its fallback; `""` if undeclared. Valid after `begin()`; the pointer stays valid. |
| `bool set_setting(const char *key, const char *value)` | Stores a declared per-network setting for the network in use, as `nesso-wifi --edit` would; `""` restores the fallback. `false` if the key is undeclared or device-wide, or the value too long. |
| `void set_logo(const uint8_t *png, size_t len)` | PNG drawn centred at the top of the boot screen instead of the title, scaled to fit 60 px of height. The data must outlive the object. |
| `static constexpr size_t MAX_NETWORKS` | 20 (also `MAX_SETTINGS` 8, `VALUE_MAX` 64, `SETTINGS_MAX` 256). |
| `struct Network { char ssid[33]; char pass[65]; char settings[256]; }` | A saved network; `settings` is a JSON object or empty. |

`ssid()`, `password()` and `setting()` return pointers into the object, valid
for its lifetime, so it is safe to hand them to code that keeps them, such as
`Mads::Agent::begin`. See `examples/nesso_n1_agent` for a larger sketch.

During `begin()` the library draws through a 240 x 135 off-screen sprite and
frees it before returning (it draws directly if the allocation fails).

### NessoGestures

Taps and swipes in display coordinates. Call `poll()` at 30 Hz or more.

| Member | Description |
| --- | --- |
| `NessoGestures(NessoTouch &touch, uint8_t rotation = 1)` | `rotation` must match `setRotation()`. |
| `Gesture poll()` | Reports once, when the finger lifts: `none`, `tap`, `swipe_left`, `swipe_right`, `swipe_up`, `swipe_down`. |
| `int16_t x() const`, `int16_t y() const` | Where the last gesture started (for a tap, where it happened). |

A tap moves less than 12 px and lasts under 500 ms. A swipe needs 30 px of
travel along its dominant axis.

## Companion CLI: nesso-wifi

Source in `extras/nesso-wifi`. It uses SimpleBLE, cxxopts, fmt, rang and
nlohmann/json, all fetched by CMake (FetchContent) at configure time.

```sh
cd extras/nesso-wifi
cmake -Bbuild -GNinja && cmake --build build
./build/nesso-wifi                           # interactive
./build/nesso-wifi --ssid Home --password secret
./build/nesso-wifi --list                    # list nearby Nesso devices
./build/nesso-wifi --saved                   # networks saved on the Nesso
./build/nesso-wifi --forget Home --forget Old
./build/nesso-wifi --forget-all
```

Put the Nesso in setup mode first. Interactive mode scans through the device,
lists networks with signal and security, and asks for a number, `r` (rescan),
`h` (hidden SSID), `s` (saved networks) or `q`. The saved-networks screen lists
what the Nesso remembers and takes a number to forget one, or `a` to forget
all (asks for confirmation). The password prompt does not echo; an empty password
goes back. Passwords are never printed.

| Option | Default | Meaning |
| --- | --- | --- |
| `--device NAME` | | Connect to this Nesso (e.g. `Nesso-A1B2`). |
| `--ssid S` | | Skip the interactive scan and join `S`. |
| `--password P` | empty | Password, with `--ssid` (empty means open network). |
| `--scan-time N` | 5 | Seconds of BLE scanning. |
| `--timeout N` | 30 | Seconds to wait for the join result. |
| `--list` | | List devices and exit. |
| `--saved` | | List the networks saved on the Nesso and exit. |
| `--forget S` | | Forget saved network `S`; repeatable. |
| `--forget-all` | | Forget every saved network. |
| `-h, --help` | | Help. |

Exit codes: 0 success, 1 failure, 2 no device found. `--list` exits 0.
`--saved`, `--forget` and `--forget-all` combine with each other but not with
`--ssid`; the Nesso stays in setup mode afterwards.

On macOS the terminal app needs Bluetooth permission (System Settings >
Privacy & Security > Bluetooth).

Licensing: SimpleBLE is BUSL-1.1, free for non-commercial use only. Commercial
use of the CLI needs a SimpleBLE license.

## BLE protocol

For writing another client. The device advertises the service UUID and the name
`Nesso-XXXX`, where XXXX is the last two bytes of the WiFi MAC in uppercase hex.
It advertises only in setup mode, and resumes after a client disconnects. The
device asks for the maximum MTU; values up to 512 bytes need long reads and
long writes if the negotiated MTU is smaller.

| Item | UUID | Properties |
| --- | --- | --- |
| Service | `9b010000-7818-4a97-8c38-952acc340fe8` | |
| STATUS | `9b010001-7818-4a97-8c38-952acc340fe8` | read, notify |
| COMMAND | `9b010002-7818-4a97-8c38-952acc340fe8` | write (with response) |
| NETWORKS | `9b010003-7818-4a97-8c38-952acc340fe8` | read |
| CREDENTIALS | `9b010004-7818-4a97-8c38-952acc340fe8` | write (with response) |
| SAVED | `9b010005-7818-4a97-8c38-952acc340fe8` | read |
| SCHEMA | `9b010006-7818-4a97-8c38-952acc340fe8` | read |
| SETTINGS | `9b010007-7818-4a97-8c38-952acc340fe8` | write (with response) |

Values are UTF-8 text. Use write-with-response for COMMAND, CREDENTIALS and
SETTINGS (there is no write-without-response property), and long reads for
NETWORKS and SAVED.

**STATUS** holds the latest state and notifies on every change. Initial value
`ready`.

| Value | Meaning |
| --- | --- |
| `ready` | Idle, nothing done yet. |
| `scanning` | A scan started. |
| `scanned:<n>` | Scan finished; NETWORKS holds `n` entries. |
| `connecting:<ssid>` | A join from CREDENTIALS started. |
| `connected:<ip>` | Joined and saved. The device closes BLE about 1 s later. |
| `failed:auth` | Password refused. |
| `failed:not_found` | The network is not visible to the device. |
| `failed:timeout` | No result within the join timeout (15 s). |
| `failed:bad_request` | Unknown COMMAND; CREDENTIALS or SETTINGS not valid JSON, `ssid` missing, empty or over 32 bytes, or `pass` over 64 bytes; a setting that is undeclared, not a string, 64 bytes or longer, or that would take the network past 255 bytes of settings. |
| `failed:scan` | The WiFi scan could not start or failed. |
| `failed:busy` | A scan or join is already running. |
| `saved:<total>` | SAVED holds the requested page of the `total` saved networks. |
| `forgot:<n>` | Network(s) forgotten; `n` remain. |
| `edited:<ssid>` | SETTINGS applied to that saved network; `edited:` (nothing after the colon) for the device-wide settings. |
| `failed:not_saved` | `forget:<ssid>` named a network that is not saved. |

**COMMAND**: one of

| Value | Effect |
| --- | --- |
| `scan` | Scan for WiFi networks; results in NETWORKS. |
| `saved`, `saved:<offset>` | Fill SAVED with the saved list from index `offset` (default 0). |
| `forget:<ssid>` | Forget one saved network (everything after the first colon is the SSID). |
| `forget_all` | Forget every saved network. |

**SAVED**: JSON object
`{"total":N,"offset":K,"device":{"name":"lab-imu"},"networks":[{"ssid":"Home","settings":{"address":"10.0.0.5"}}]}`,
one page of the saved list, most recently used first, starting at index `K`,
with as many networks as fit in 512 bytes (20 do not). `settings` holds only
the stored keys; any other declared key has its SCHEMA default. To read all of
them, write `saved`, then `saved:<count so far>` until you have `total`.
`device` holds the stored device-wide settings, on every page.

**NETWORKS**: JSON array `[[ssid, rssi, auth], ...]`, for example
`[["Home",-48,1],["Cafe",-71,0]]`. `auth` is 0 open, 1 personal (WPA/WPA2/WPA3
PSK), 2 enterprise. Entries are sorted by RSSI, strongest first, one per SSID,
hidden SSIDs excluded, and the array is cut so the text stays within 512 bytes.
The value is `[]` until the first scan completes.

**SCHEMA**: the settings the sketch declared, `[[key, label, default, required, device], ...]`,
e.g. `[["room","MADS discovery room","",false,false],["name","Agent name","Nesso-D948",false,true]]`;
`[]` when there are none. `device` is true for a device-wide setting. The device does not enforce `required`; clients
should.

**SETTINGS**: `{"ssid":"Home","settings":{"address":"10.0.0.9"}}` edits a saved
network without its password; `{"settings":{"name":"lab-imu"}}` (no `ssid`)
edits the device-wide settings. Given keys are merged in; `""` removes a stored
value, so the key falls back to its default. A key of the other kind
(per-network vs device-wide) is refused. Replies `edited:<ssid>` (or
`edited:`), `failed:not_saved` or `failed:bad_request`.

**CREDENTIALS**: JSON object
`{"ssid": "Home", "pass": "secret", "settings": {"address": "10.0.0.5"}}`, up to
512 bytes. `settings` is optional (per-network keys only) and, if the SSID is already
saved, merged over its stored settings; invalid settings fail the request before any join. `pass` is optional and defaults to empty (open network).

Typical sequence:

1. Connect, subscribe to STATUS notifications, read SCHEMA.
2. Write `scan` to COMMAND.
3. Wait for `scanned:<n>` (or `failed:`), then read NETWORKS.
4. Write the CREDENTIALS JSON, with a value for every required setting.
5. Wait for `connected:<ip>` or `failed:<reason>`. After `connected:` the device
   disconnects about 1 s later; after `failed:` it stays in setup mode and you
   may write again.

Commands sent while a scan or join is running get `failed:busy`. The device does
not reject enterprise networks itself (the join just fails); clients should
refuse `auth` 2.

## Limitations

* WPA-Enterprise networks are not supported.
* There is no BLE pairing or encryption. Credentials cross the air in clear
  during setup, and anyone in range of a device in setup mode can provision it.
  Do not provision in an untrusted place.
* Passwords are stored in plain text in flash unless flash encryption is on.
