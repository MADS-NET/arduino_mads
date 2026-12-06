#include "NessoWiFiManager.h"

#include <ArduinoJson.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <atomic>
#include <esp_mac.h>
#include <vector>

namespace {

// BLE protocol: see README.md. Keep in sync with the nesso-wifi CLI.
const char *SERVICE_UUID = "9b010000-7818-4a97-8c38-952acc340fe8";
const char *STATUS_UUID = "9b010001-7818-4a97-8c38-952acc340fe8";
const char *COMMAND_UUID = "9b010002-7818-4a97-8c38-952acc340fe8";
const char *NETWORKS_UUID = "9b010003-7818-4a97-8c38-952acc340fe8";
const char *CREDENTIALS_UUID = "9b010004-7818-4a97-8c38-952acc340fe8";
const char *SAVED_UUID = "9b010005-7818-4a97-8c38-952acc340fe8";
const char *SCHEMA_UUID = "9b010006-7818-4a97-8c38-952acc340fe8";
const char *SETTINGS_UUID = "9b010007-7818-4a97-8c38-952acc340fe8";
constexpr size_t ATT_MAX = 512; // largest GATT attribute value

const char *PREFS_NAMESPACE = "nessowifi";
// Device-wide settings, apart so that forget_all() (a clear()) keeps them.
const char *DEVICE_NAMESPACE = "nessodevice";

// BLE callbacks run in the NimBLE host task and must return fast (the write
// response waits on them), so they only hand the value over to the loop. One
// pending value per characteristic; the CLI waits for a reply before writing
// again.
struct Mailbox {
  std::atomic<bool> full{false};
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  char buf[ATT_MAX + 1];

  void put(const String &v) {
    const size_t n = v.length() < ATT_MAX ? v.length() : ATT_MAX;
    portENTER_CRITICAL(&mux);
    memcpy(buf, v.c_str(), n);
    buf[n] = '\0';
    portEXIT_CRITICAL(&mux);
    full = true;
  }
  bool take(char (&out)[ATT_MAX + 1]) {
    if (!full.exchange(false))
      return false;
    portENTER_CRITICAL(&mux);
    memcpy(out, buf, sizeof(out));
    portEXIT_CRITICAL(&mux);
    return true;
  }
};
Mailbox g_command, g_credentials, g_edits;
BLECharacteristic *g_status = nullptr;
BLECharacteristic *g_networks = nullptr;
BLECharacteristic *g_saved = nullptr;
BLECharacteristic *g_schema = nullptr;
bool g_ble_on = false;

// Set from the WiFi event task during a join attempt.
std::atomic<uint8_t> g_reason{0};
std::atomic<uint8_t> g_disconnects{0};

class ServerCallbacks : public BLEServerCallbacks {
  // A connection stops advertising; resume it so the CLI can come back.
  void onDisconnect(BLEServer *server) override { server->startAdvertising(); }
};

class MailboxCallbacks : public BLECharacteristicCallbacks {
public:
  explicit MailboxCallbacks(Mailbox &box) : _box(box) {}
  void onWrite(BLECharacteristic *c) override { _box.put(c->getValue()); }

private:
  Mailbox &_box;
};

bool is_not_found(uint8_t r) {
  return r == WIFI_REASON_NO_AP_FOUND ||
         r == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY ||
         r == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD ||
         r == WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD;
}

bool is_auth(uint8_t r) {
  return r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_AUTH_EXPIRE ||
         r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
         r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_MIC_FAILURE;
}

int auth_class(wifi_auth_mode_t a) {
  switch (a) {
  case WIFI_AUTH_OPEN:
    return 0;
  case WIFI_AUTH_ENTERPRISE:
  case WIFI_AUTH_WPA3_ENT_192:
  case WIFI_AUTH_WPA3_ENTERPRISE:
  case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    return 2;
  default:
    return 1;
  }
}

// Palette and layout (240 x 135 landscape).
constexpr uint16_t BG = 0x0841, FG = TFT_WHITE, DIM = 0x8410, ACCENT = 0xFE60;
constexpr int W = 240, H = 135;
constexpr int LIST_Y = 38, ROW_H = 19, ROWS = 4;

} // namespace

NessoWiFiManager::NessoWiFiManager(lgfx::LGFX_Device &display,
                                   NessoTouch &touch)
    : _display(display), _canvas(&display), _gestures(touch, 1) {
  // The WiFi station MAC, read from eFuse: no need to start WiFi first.
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(_device_name, sizeof(_device_name), "Nesso-%02X%02X", mac[4],
           mac[5]);
}

// ---------------------------------------------------------------------------
// Storage
//
// One NVS record per network ("s0".."s19", a slot each) plus "order", the slot
// numbers most recently used first. Joining a network only rewrites "order";
// a record is rewritten only when its contents change. (A single blob of all
// 20 networks would be ~7 KB, too big to rewrite safely in a 20 KB partition,
// and rewritten on every boot.)

namespace {
void slot_key(char (&key)[4], uint8_t slot) { snprintf(key, sizeof(key), "s%u", slot); }
} // namespace

void NessoWiFiManager::load() {
  Preferences prefs;
  if (prefs.begin(DEVICE_NAMESPACE, true)) {
    prefs.getString("settings", _device_settings, sizeof(_device_settings));
    prefs.end();
  }
  _count = 0;
  if (!prefs.begin(PREFS_NAMESPACE, true)) // fails only if never written
    return;
  uint8_t order[MAX_NETWORKS];
  const size_t n = prefs.getBytes("order", order, sizeof(order));
  for (size_t i = 0; i < n; ++i) {
    char key[4];
    slot_key(key, order[i]);
    Network &e = _list[_count];
    if (order[i] >= MAX_NETWORKS ||
        prefs.getBytes(key, &e, sizeof(e)) != sizeof(e))
      continue; // never trust storage blindly: drop what does not read back
    e.ssid[sizeof(e.ssid) - 1] = e.pass[sizeof(e.pass) - 1] = '\0';
    e.settings[sizeof(e.settings) - 1] = '\0';
    _slot[_count++] = order[i];
  }
  prefs.end();
}

void NessoWiFiManager::remember(const Network &entry) {
  size_t at = _count;
  for (size_t i = 0; i < _count; ++i)
    if (strcmp(_list[i].ssid, entry.ssid) == 0) {
      at = i;
      break;
    }
  const bool changed = at == _count || memcmp(&_list[at], &entry, sizeof(entry));
  _current = entry;
  if (at == 0 && !changed)
    return; // the usual boot: nothing to write

  uint8_t slot;
  if (at < _count) {
    slot = _slot[at];
  } else if (_count < MAX_NETWORKS) { // first free slot
    for (slot = 0; std::find(_slot, _slot + _count, slot) != _slot + _count;)
      ++slot;
    at = _count++;
  } else { // full: reuse the least recently used network's slot
    at = _count - 1;
    slot = _slot[at];
  }
  memmove(&_list[1], &_list[0], at * sizeof(Network));
  memmove(&_slot[1], &_slot[0], at);
  _list[0] = entry;
  _slot[0] = slot;

  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, false);
  if (changed) {
    char key[4];
    slot_key(key, slot);
    prefs.putBytes(key, &entry, sizeof(entry));
  }
  prefs.putBytes("order", _slot, _count);
  prefs.end();
}

bool NessoWiFiManager::forget(const char *ssid) {
  for (size_t i = 0; i < _count; ++i)
    if (strcmp(_list[i].ssid, ssid) == 0) {
      Preferences prefs;
      prefs.begin(PREFS_NAMESPACE, false);
      char key[4];
      slot_key(key, _slot[i]);
      prefs.remove(key); // don't leave the password behind
      --_count;
      memmove(&_list[i], &_list[i + 1], (_count - i) * sizeof(Network));
      memmove(&_slot[i], &_slot[i + 1], _count - i);
      prefs.putBytes("order", _slot, _count);
      prefs.end();
      return true;
    }
  return false;
}

void NessoWiFiManager::forget_all() {
  _count = 0;
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, false);
  prefs.clear();
  prefs.end();
}

void NessoWiFiManager::update(size_t i, const Network &entry) {
  _list[i] = entry;
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, false);
  char key[4];
  slot_key(key, _slot[i]);
  prefs.putBytes(key, &entry, sizeof(entry));
  prefs.end();
}

// ---------------------------------------------------------------------------
// Per-network settings

bool NessoWiFiManager::add_setting(const char *key, const char *label,
                                   const char *fallback, bool required) {
  return declare(key, label, fallback, required, false);
}

bool NessoWiFiManager::add_device_setting(const char *key, const char *label,
                                          const char *fallback) {
  return declare(key, label, fallback, false, true);
}

bool NessoWiFiManager::declare(const char *key, const char *label,
                               const char *fallback, bool required,
                               bool device) {
  if (_n_declared == MAX_SETTINGS || !key || !*key || strlen(key) > 15 ||
      !fallback || strlen(fallback) >= VALUE_MAX)
    return false;
  _declared[_n_declared++] = {key, label ? label : key, fallback, required,
                              device};
  JsonDocument doc;
  schema_json(doc);
  if (measureJson(doc) > ATT_MAX) { // must fit one BLE attribute
    --_n_declared;
    return false;
  }
  return true;
}

bool NessoWiFiManager::set_setting(const char *key, const char *value) {
  size_t i = 0;
  while (i < _count && strcmp(_list[i].ssid, _current.ssid) != 0)
    ++i;
  if (i == _count)
    return false; // begin() has not joined a saved network
  JsonDocument change;
  change[key] = value;
  Network entry = _list[i];
  if (!merge_settings(entry.settings, change.as<JsonVariantConst>(), false))
    return false;
  update(i, entry);
  _current = entry;
  resolve_settings();
  return true;
}

const char *NessoWiFiManager::setting(const char *key) const {
  for (size_t i = 0; i < _n_declared; ++i)
    if (strcmp(_declared[i].key, key) == 0)
      return _values[i];
  return "";
}

void NessoWiFiManager::schema_json(JsonDocument &doc) const {
  JsonArray a = doc.to<JsonArray>();
  for (size_t i = 0; i < _n_declared; ++i) {
    JsonArray e = a.add<JsonArray>();
    e.add(_declared[i].key);
    e.add(_declared[i].label);
    e.add(_declared[i].fallback);
    e.add(_declared[i].required);
    e.add(_declared[i].device);
  }
}

bool NessoWiFiManager::merge_settings(char (&json)[SETTINGS_MAX],
                                      JsonVariantConst changes,
                                      bool device) const {
  if (changes.isNull())
    return true;
  if (!changes.is<JsonObjectConst>())
    return false;
  JsonDocument doc;
  if (deserializeJson(doc, json) || !doc.is<JsonObject>())
    doc.to<JsonObject>(); // unset or unreadable: start empty
  for (JsonPairConst kv : changes.as<JsonObjectConst>()) {
    const char *key = kv.key().c_str();
    bool declared = false;
    for (size_t i = 0; i < _n_declared && !declared; ++i)
      declared = _declared[i].device == device &&
                 strcmp(_declared[i].key, key) == 0;
    if (!declared || !kv.value().is<const char *>())
      return false;
    const char *value = kv.value().as<const char *>();
    if (strlen(value) >= VALUE_MAX)
      return false;
    if (*value)
      doc[key] = value;
    else
      doc.remove(key); // "" means back to the declared default
  }
  if (measureJson(doc) >= SETTINGS_MAX)
    return false;
  serializeJson(doc, json, SETTINGS_MAX);
  return true;
}

void NessoWiFiManager::resolve_settings() {
  JsonDocument net, dev;
  deserializeJson(net, _current.settings); // unset: every key falls back
  deserializeJson(dev, _device_settings);
  for (size_t i = 0; i < _n_declared; ++i) {
    const JsonDocument &doc = _declared[i].device ? dev : net;
    strlcpy(_values[i], doc[_declared[i].key] | _declared[i].fallback,
            VALUE_MAX);
  }
}

void NessoWiFiManager::save_device_settings() {
  Preferences prefs;
  prefs.begin(DEVICE_NAMESPACE, false);
  prefs.putString("settings", _device_settings);
  prefs.end();
}

// ---------------------------------------------------------------------------
// Top-level flow

void NessoWiFiManager::begin() {
  if (_canvas.createSprite(W, H))
    _use_canvas = true;

  WiFi.persistent(false); // the list below is the only store of credentials
  WiFi.mode(WIFI_STA);

  _attempt_event_id = WiFi.onEvent(
      [](arduino_event_id_t, arduino_event_info_t info) {
        g_reason = info.wifi_sta_disconnected.reason;
        g_disconnects = g_disconnects + 1;
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  load();
  const bool setup = _count == 0 || boot_window();
  if (setup)
    setup_mode(_count == 0 ? "No saved networks yet" : nullptr);
  else if (!join_known())
    setup_mode("Saved networks unreachable");

  WiFi.removeEvent(_attempt_event_id);
  WiFi.setAutoReconnect(true);
  resolve_settings();
  if (_use_canvas)
    _canvas.deleteSprite();
  _use_canvas = false;
}

bool NessoWiFiManager::boot_window() {
  const uint32_t start = millis();
  _confirm_was = false; // a button held since power-up still counts
  uint32_t last_draw = 0;
  while (millis() - start < _boot_window_ms) {
    if (pressed(_confirm, _confirm_was))
      return true;
    if (millis() - last_draw > 40) {
      last_draw = millis();
      draw_boot(float(millis() - start) / _boot_window_ms);
    }
    delay(10);
  }
  return false;
}

bool NessoWiFiManager::join(const Network &network) {
  start_attempt(network);
  char line[40];
  for (;;) {
    const Attempt a = poll_attempt();
    if (a == Attempt::ok)
      return true;
    if (a != Attempt::pending) {
      WiFi.disconnect();
      return false;
    }
    snprintf(line, sizeof(line), "%lu s",
             (unsigned long)((millis() - _attempt_start) / 1000));
    draw_message("Connecting to", network.ssid, line);
    delay(100);
  }
}

bool NessoWiFiManager::join_known() {
  if (join(_list[0])) {
    remember(_attempt);
    return true;
  }
  if (_count < 2)
    return false;

  draw_message("Scanning", "for other saved networks", nullptr);
  const int n = WiFi.scanNetworks();
  // Indices, not copies: 20 Networks would be 7 KB of an 8 KB stack. Safe
  // because _list is only reordered by remember(), right before returning.
  uint8_t candidates[MAX_NETWORKS];
  size_t k = 0;
  for (size_t i = 1; i < _count; ++i)
    for (int j = 0; j < n; ++j)
      if (WiFi.SSID(j) == _list[i].ssid) {
        candidates[k++] = i;
        break;
      }
  WiFi.scanDelete();
  for (size_t i = 0; i < k; ++i)
    if (join(_list[candidates[i]])) {
      remember(_attempt);
      return true;
    }
  return false;
}

void NessoWiFiManager::setup_mode(const char *message) {
  enum class State { idle, scanning, joining_ble, joining_saved };
  State state = State::idle;
  int highlight = 0;
  char status[48];
  strlcpy(status, message ? message : "Swipe to choose, yellow to join",
          sizeof(status));
  _scroll = 0;
  _confirm_was = _next_was = true; // ignore a press carried over from boot

  ble_start();
  uint32_t last_draw = 0;
  bool dirty = true;
  for (;;) {
    char cmd[ATT_MAX + 1]; // one buffer for all three mailboxes: stack is 8 KB
    if (g_command.take(cmd)) {
      const bool scan = strcmp(cmd, "scan") == 0;
      const bool saved = strncmp(cmd, "saved", 5) == 0 &&
                         (cmd[5] == '\0' || cmd[5] == ':');
      const bool forget_one = strncmp(cmd, "forget:", 7) == 0;
      const bool forget_every = strcmp(cmd, "forget_all") == 0;
      if (!scan && !saved && !forget_one && !forget_every) {
        ble_status("failed:bad_request");
      } else if (state != State::idle) {
        ble_status("failed:busy");
      } else if (scan) {
        if (WiFi.scanNetworks(true) == WIFI_SCAN_FAILED) {
          ble_status("failed:scan");
        } else {
          state = State::scanning;
          ble_status("scanning");
          strlcpy(status, "Scanning for nesso-wifi...", sizeof(status));
          dirty = true;
        }
      } else if (saved) {
        ble_publish_saved(cmd[5] == ':' ? strtoul(cmd + 6, nullptr, 10) : 0);
      } else if (forget_one && !forget(cmd + 7)) {
        ble_status("failed:not_saved");
      } else {
        if (forget_every)
          forget_all();
        char s[24];
        snprintf(s, sizeof(s), "forgot:%u", unsigned(_count));
        ble_status(s);
        snprintf(status, sizeof(status), "Forgot %s",
                 forget_every ? "all networks" : cmd + 7);
        if (size_t(highlight) >= _count)
          highlight = _count ? _count - 1 : 0;
        dirty = true;
      }
    }
    if (state == State::scanning) {
      const int n = WiFi.scanComplete();
      if (n >= 0) {
        ble_publish_scan(n);
        WiFi.scanDelete();
        state = State::idle;
        strlcpy(status, "Swipe to choose, yellow to join", sizeof(status));
        dirty = true;
      } else if (n == WIFI_SCAN_FAILED) {
        ble_status("failed:scan");
        state = State::idle;
      }
    }

    // {"ssid":..., "settings":{...}} for a saved network; without "ssid",
    // the device-wide settings.
    if (g_edits.take(cmd)) {
      JsonDocument doc;
      const bool bad = deserializeJson(doc, cmd) || !doc.is<JsonObject>();
      const bool device = !bad && !doc["ssid"].is<const char *>();
      const char *ssid = device ? nullptr : doc["ssid"].as<const char *>();
      size_t i = 0;
      while (ssid && i < _count && strcmp(_list[i].ssid, ssid) != 0)
        ++i;
      Network entry = {};
      if (ssid && i < _count)
        entry = _list[i];
      if (state != State::idle) {
        ble_status("failed:busy");
      } else if (bad || (device && !doc["ssid"].isNull())) {
        ble_status("failed:bad_request");
      } else if (device) {
        char json[SETTINGS_MAX];
        memcpy(json, _device_settings, sizeof(json));
        if (!merge_settings(json, doc["settings"], true)) {
          ble_status("failed:bad_request");
        } else {
          memcpy(_device_settings, json, sizeof(json));
          save_device_settings();
          ble_status("edited:");
          strlcpy(status, "Device settings saved", sizeof(status));
          dirty = true;
        }
      } else if (i == _count) {
        ble_status("failed:not_saved");
      } else if (!merge_settings(entry.settings, doc["settings"], false)) {
        ble_status("failed:bad_request");
      } else {
        update(i, entry);
        char s[48];
        snprintf(s, sizeof(s), "edited:%s", entry.ssid);
        ble_status(s);
        snprintf(status, sizeof(status), "Settings saved for %s", entry.ssid);
        dirty = true;
      }
    }

    if (g_credentials.take(cmd)) {
      JsonDocument doc;
      const char *ssid = nullptr, *pass = nullptr;
      if (!deserializeJson(doc, cmd)) {
        ssid = doc["ssid"] | (const char *)nullptr;
        pass = doc["pass"] | "";
      }
      // New settings merge over what this network already has, if saved.
      Network entry = {};
      if (ssid) {
        strlcpy(entry.ssid, ssid, sizeof(entry.ssid));
        strlcpy(entry.pass, pass, sizeof(entry.pass));
        for (size_t i = 0; i < _count; ++i)
          if (strcmp(_list[i].ssid, ssid) == 0)
            memcpy(entry.settings, _list[i].settings, sizeof(entry.settings));
      }
      if (state != State::idle) {
        ble_status("failed:busy");
      } else if (!ssid || !*ssid || strlen(ssid) > 32 || strlen(pass) > 64 ||
                 !merge_settings(entry.settings, doc["settings"], false)) {
        ble_status("failed:bad_request");
      } else {
        start_attempt(entry);
        state = State::joining_ble;
        char s[48];
        snprintf(s, sizeof(s), "connecting:%s", ssid);
        ble_status(s);
        snprintf(status, sizeof(status), "Joining %s", ssid);
        dirty = true;
      }
    }

    if (state == State::joining_ble || state == State::joining_saved) {
      const Attempt a = poll_attempt();
      if (a == Attempt::ok) {
        remember(_attempt);
        if (state == State::joining_ble) {
          char s[48];
          snprintf(s, sizeof(s), "connected:%s",
                   WiFi.localIP().toString().c_str());
          ble_status(s);
          draw_message("Connected to", _attempt.ssid, "Saved. Closing BLE...");
          delay(1000); // let the notification reach the CLI
        }
        ble_stop();
        return;
      }
      if (a != Attempt::pending) {
        WiFi.disconnect();
        const char *reason = a == Attempt::auth        ? "auth"
                             : a == Attempt::not_found ? "not_found"
                                                       : "timeout";
        if (state == State::joining_ble) {
          char s[32];
          snprintf(s, sizeof(s), "failed:%s", reason);
          ble_status(s);
        }
        snprintf(status, sizeof(status), "%s: %s",
                 a == Attempt::auth        ? "Wrong password"
                 : a == Attempt::not_found ? "Not found"
                                           : "Timed out",
                 _attempt.ssid);
        state = State::idle;
        dirty = true;
      }
    }

    if (state == State::idle && _count > 0) {
      if (pressed(_next, _next_was)) {
        highlight = (highlight + 1) % _count;
        dirty = true;
      }
      // Swipes move the highlight the way the finger goes; no wrap, so the
      // ends of the list can be felt. (Taps on 19 px rows proved unreliable.)
      const auto g = _gestures.poll();
      if (g == NessoGestures::Gesture::swipe_up && highlight > 0) {
        --highlight;
        dirty = true;
      } else if (g == NessoGestures::Gesture::swipe_down &&
                 size_t(highlight) + 1 < _count) {
        ++highlight;
        dirty = true;
      }
      if (pressed(_confirm, _confirm_was)) {
        start_attempt(_list[highlight]);
        state = State::joining_saved;
        snprintf(status, sizeof(status), "Joining %s", _list[highlight].ssid);
        dirty = true;
      }
    }

    if (dirty || millis() - last_draw > 1000) { // also refreshes the timer
      if (highlight < _scroll)
        _scroll = highlight;
      if (highlight >= _scroll + ROWS)
        _scroll = highlight - ROWS + 1;
      draw_setup(highlight, status);
      dirty = false;
      last_draw = millis();
    }
    delay(10);
  }
}

// ---------------------------------------------------------------------------
// Join attempts

void NessoWiFiManager::start_attempt(const Network &network) {
  _attempt = network; // copy: _list may be reordered before it finishes
  WiFi.setAutoReconnect(false);
  WiFi.disconnect();
  g_reason = 0;
  g_disconnects = 0;
  WiFi.begin(_attempt.ssid, _attempt.pass[0] ? _attempt.pass : nullptr);
  _attempt_start = millis();
}

NessoWiFiManager::Attempt NessoWiFiManager::poll_attempt() {
  if (WiFi.status() == WL_CONNECTED)
    return Attempt::ok;
  const uint8_t reason = g_reason;
  // The core retries a first connection once by itself, so one disconnect
  // is not yet a verdict; two with a definite reason are.
  if (g_disconnects >= 2) {
    if (is_not_found(reason))
      return Attempt::not_found;
    if (is_auth(reason))
      return Attempt::auth;
  }
  if (millis() - _attempt_start < _connect_timeout_ms)
    return Attempt::pending;
  return is_not_found(reason) ? Attempt::not_found
         : is_auth(reason)    ? Attempt::auth
                              : Attempt::timeout;
}

// ---------------------------------------------------------------------------
// BLE

void NessoWiFiManager::ble_start() {
  BLEDevice::init(_device_name);
  BLEDevice::setMTU(ATT_MAX + 5);
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());
  BLEService *service = server->createService(SERVICE_UUID);

  g_status = service->createCharacteristic(
      STATUS_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  service
      ->createCharacteristic(COMMAND_UUID, BLECharacteristic::PROPERTY_WRITE)
      ->setCallbacks(new MailboxCallbacks(g_command));
  g_networks = service->createCharacteristic(
      NETWORKS_UUID, BLECharacteristic::PROPERTY_READ);
  service
      ->createCharacteristic(CREDENTIALS_UUID,
                             BLECharacteristic::PROPERTY_WRITE)
      ->setCallbacks(new MailboxCallbacks(g_credentials));
  g_saved = service->createCharacteristic(SAVED_UUID,
                                         BLECharacteristic::PROPERTY_READ);
  g_schema = service->createCharacteristic(SCHEMA_UUID,
                                          BLECharacteristic::PROPERTY_READ);
  service
      ->createCharacteristic(SETTINGS_UUID, BLECharacteristic::PROPERTY_WRITE)
      ->setCallbacks(new MailboxCallbacks(g_edits));
  {
    JsonDocument doc;
    schema_json(doc);
    char buf[ATT_MAX + 1];
    const size_t len = serializeJson(doc, buf, sizeof(buf));
    g_schema->setValue((uint8_t *)buf, len);
  }
  g_status->setValue("ready");
  g_networks->setValue("[]");
  service->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
  g_ble_on = true;
}

void NessoWiFiManager::ble_stop() {
  if (!g_ble_on)
    return;
  BLEDevice::deinit(true); // true: hand the controller's RAM back for good
  g_status = g_networks = g_saved = g_schema = nullptr;
  g_ble_on = false;
}

void NessoWiFiManager::ble_status(const char *status) {
  if (!g_status)
    return;
  g_status->setValue(status);
  g_status->notify();
}

void NessoWiFiManager::ble_publish_scan(int n) {
  // Strongest first, one entry per SSID, hidden networks left out.
  std::vector<int> order;
  for (int i = 0; i < n; ++i)
    if (WiFi.SSID(i).length())
      order.push_back(i);
  std::sort(order.begin(), order.end(),
            [](int a, int b) { return WiFi.RSSI(a) > WiFi.RSSI(b); });

  JsonDocument doc;
  JsonArray list = doc.to<JsonArray>();
  int shown = 0;
  for (int k : order) {
    const String ssid = WiFi.SSID(k);
    bool dup = false;
    for (JsonArrayConst e : list)
      if (ssid == e[0].as<const char *>()) {
        dup = true;
        break;
      }
    if (dup)
      continue;
    JsonArray e = list.add<JsonArray>();
    e.add(ssid);
    e.add(WiFi.RSSI(k));
    e.add(auth_class(WiFi.encryptionType(k)));
    if (measureJson(doc) > ATT_MAX) { // keep the value within one attribute
      list.remove(list.size() - 1);
      break;
    }
    ++shown;
  }
  char buf[ATT_MAX + 1];
  const size_t len = serializeJson(doc, buf, sizeof(buf));
  g_networks->setValue((uint8_t *)buf, len);
  char s[24];
  snprintf(s, sizeof(s), "scanned:%d", shown);
  ble_status(s);
}

void NessoWiFiManager::ble_publish_saved(size_t offset) {
  // One page: 20 SSIDs of up to 32 bytes do not fit in one attribute.
  JsonDocument doc;
  doc["total"] = _count;
  doc["offset"] = offset;
  doc["device"] = serialized(_device_settings[0] ? _device_settings : "{}");
  JsonArray networks = doc["networks"].to<JsonArray>();
  for (size_t i = offset; i < _count; ++i) {
    JsonObject n = networks.add<JsonObject>();
    n["ssid"] = _list[i].ssid;
    // Stored text is JSON this class wrote; splice it in as is.
    n["settings"] = serialized(_list[i].settings[0] ? _list[i].settings : "{}");
    if (measureJson(doc) > ATT_MAX) {
      networks.remove(networks.size() - 1);
      break;
    }
  }
  char buf[ATT_MAX + 1];
  const size_t len = serializeJson(doc, buf, sizeof(buf));
  g_saved->setValue((uint8_t *)buf, len);
  char s[16];
  snprintf(s, sizeof(s), "saved:%u", unsigned(_count));
  ble_status(s);
}

// ---------------------------------------------------------------------------
// Input

bool NessoWiFiManager::pressed(ExpanderPin pin, bool &was) {
  const bool down = digitalRead(pin) == LOW; // keys pull to ground
  const bool edge = down && !was && millis() - _last_edge > 50; // debounce
  if (edge)
    _last_edge = millis();
  was = down;
  return edge;
}

// ---------------------------------------------------------------------------
// Drawing

void NessoWiFiManager::push() {
  if (_use_canvas)
    _canvas.pushSprite(0, 0);
}

void NessoWiFiManager::draw_boot(float progress) {
  auto &g = gfx();
  g.fillScreen(BG);
  g.setTextDatum(textdatum_t::top_left);
  int y = 34; // first text line, below the logo or title
  if (_logo && _logo_len > 24) {
    // Size from the PNG header (IHDR: big-endian width, height at 16 and 20)
    // so any logo is centred; scaled down if it is too big for the space.
    auto be32 = [this](int at) {
      return int(_logo[at]) << 24 | _logo[at + 1] << 16 | _logo[at + 2] << 8 |
             _logo[at + 3];
    };
    const int w = be32(16), h = be32(20);
    const float scale = std::min({1.0f, float(W - 16) / w, 60.0f / h});
    g.drawPng(_logo, _logo_len, (W - int(w * scale)) / 2, 4, 0, 0, 0, 0,
              scale, scale);
    y = 4 + int(h * scale) + 6;
  } else {
    g.setFont(&fonts::FreeSansBold9pt7b);
    g.setTextColor(FG);
    g.drawString("Nesso N1", 8, 6);
  }
  g.setFont(&fonts::Font2);
  g.setTextColor(DIM);
  g.drawString("Joining", 8, y);
  g.setTextColor(FG);
  g.drawString(_list[0].ssid, 66, y);
  g.setTextColor(ACCENT);
  g.drawString("Press the yellow button", 8, y + 22);
  g.drawString("for WiFi setup", 8, y + 40);
  const int w = int(progress * (W - 16));
  g.drawRect(8, 112, W - 16, 12, DIM);
  g.fillRect(8, 112, w > W - 16 ? W - 16 : w, 12, ACCENT);
  push();
}

void NessoWiFiManager::draw_message(const char *title, const char *line1,
                                    const char *line2) {
  auto &g = gfx();
  g.fillScreen(BG);
  g.setTextDatum(textdatum_t::top_left);
  g.setFont(&fonts::FreeSansBold9pt7b);
  g.setTextColor(FG);
  g.drawString(title, 8, 10);
  g.setFont(&fonts::Font2);
  g.setTextColor(ACCENT);
  if (line1)
    g.drawString(line1, 8, 50);
  g.setTextColor(DIM);
  if (line2)
    g.drawString(line2, 8, 76);
  push();
}

void NessoWiFiManager::draw_setup(int highlight, const char *status) {
  auto &g = gfx();
  g.fillScreen(BG);
  g.setTextDatum(textdatum_t::top_left);
  g.setFont(&fonts::FreeSansBold9pt7b);
  g.setTextColor(FG);
  g.drawString("WiFi setup", 8, 4);
  g.setFont(&fonts::Font2);
  g.setTextColor(ACCENT);
  g.setTextDatum(textdatum_t::top_right);
  g.drawString(_device_name, W - 6, 6);
  g.setTextDatum(textdatum_t::top_left);
  g.drawFastHLine(0, 30, W, DIM);

  if (_count == 0) {
    g.setTextColor(FG);
    g.drawString("Run  nesso-wifi  on a computer", 8, 46);
    g.setTextColor(DIM);
    g.drawString("to choose a network over BLE", 8, 66);
  } else {
    for (int r = 0; r < ROWS && size_t(_scroll + r) < _count; ++r) {
      const int i = _scroll + r, y = LIST_Y + r * ROW_H;
      if (i == highlight) {
        g.fillRoundRect(4, y - 1, W - 8, ROW_H - 1, 3, ACCENT);
        g.setTextColor(TFT_BLACK);
      } else {
        g.setTextColor(FG);
      }
      g.drawString(_list[i].ssid, 10, y + 1);
    }
    if (_count > size_t(ROWS)) { // scroll position
      const int track = ROWS * ROW_H;
      const int len = track * ROWS / int(_count);
      const int top = LIST_Y + track * _scroll / int(_count);
      g.fillRect(W - 3, top, 2, len, DIM);
    }
  }
  g.drawFastHLine(0, H - 21, W, DIM);
  g.setTextColor(DIM);
  g.drawString(status, 6, H - 18);
  push();
}
