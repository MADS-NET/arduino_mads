// NessoWiFiManager -- WiFi selection and BLE provisioning for the Arduino
// Nesso N1.
//
//   NessoDisplay display;
//   NessoTouch touch;
//   NessoWiFiManager wifi(display, touch);
//
//   void setup() {
//     display.begin();
//     display.setRotation(1);   // landscape, as every screen here assumes
//     touch.begin();
//     wifi.begin();             // returns once WiFi is connected
//   }
//
// What begin() does:
//
// * Shows a 2 s boot window with a progress bar. Pressing the confirm
//   (yellow) button inside it enters setup mode.
// * Otherwise, with known networks stored, it joins the most recently used
//   one; if that fails it tries the other known networks that are on the air,
//   most recent first, and enters setup mode only if none of them works.
// * With no known networks it goes straight to setup mode.
//
// Setup mode runs two things at once:
//
// * a BLE GATT service, driven by the `nesso-wifi` companion CLI, that scans
//   for networks, accepts new credentials, and lists or forgets saved ones
//   (protocol in README.md);
// * the list of known networks on the display: swiping up/down (or the other
//   button) moves the highlight, the confirm button joins that network.
//
// Whichever succeeds first wins: BLE is shut down and begin() returns.
//
// Known networks persist in NVS (the ESP32's EEPROM) as a list of at most 20,
// most recently used first. Joining one moves it to the front; adding a 21st
// evicts the one used longest ago. Passwords are stored in plain text, as in
// any ESP32 sketch, unless flash encryption is enabled.
#pragma once

#include "NessoGestures.h"
#include <ArduinoJson.h>
#include <Arduino_Nesso_N1.h>
#include <WiFi.h>

class NessoWiFiManager {
public:
  static constexpr size_t MAX_NETWORKS = 20;
  static constexpr size_t MAX_SETTINGS = 8;
  static constexpr size_t VALUE_MAX = 64;     // per setting value, incl. NUL
  static constexpr size_t SETTINGS_MAX = 256; // per network, as JSON, incl. NUL

  struct Network {
    char ssid[33];               // 32 bytes + NUL (802.11 limit)
    char pass[65];               // 64 bytes + NUL (WPA2 PSK limit)
    char settings[SETTINGS_MAX]; // JSON object of string values, or ""
  };

  NessoWiFiManager(lgfx::LGFX_Device &display, NessoTouch &touch);

  /// Blocks until WiFi is connected; see the file comment. The display must
  /// already be begun and in landscape (setRotation(1)), the touch begun.
  void begin();

  /// The network in use. The pointers stay valid for the object's lifetime,
  /// so they can be handed to code that keeps them (e.g. Mads::Agent::begin).
  const char *ssid() const { return _current.ssid; }
  const char *password() const { return _current.pass; }

  /// Declares a per-network setting, e.g. a server address. `nesso-wifi`
  /// asks for it when adding a network and can edit it later, and will not
  /// accept an empty value for a `required` one. Call before begin(). The
  /// strings must outlive this object (literals do). Fails when 8 are
  /// declared, the key is empty or over 15 bytes, or the list would not fit
  /// one BLE read.
  bool add_setting(const char *key, const char *label,
                   const char *fallback = "", bool required = false);

  /// Declares a device-wide setting: one value for the board whatever the
  /// network, e.g. its name on a server. `nesso-wifi --set KEY=VALUE` edits it
  /// (no SSID needed) and "" puts it back to the fallback, so it is never
  /// required. Same rules as add_setting(), with which it shares the 8 slots
  /// and the keys; stored apart from the networks, so forget_all() keeps it.
  bool add_device_setting(const char *key, const char *label,
                          const char *fallback = "");

  /// A declared setting's value: for a per-network one, what was stored with
  /// the network in use; for a device-wide one, what was stored for the
  /// board; else the fallback; "" for an undeclared key. Valid after begin(),
  /// and the pointer stays valid (safe to keep, as Mads::Agent::begin does).
  const char *setting(const char *key) const;

  /// Stores a declared per-network setting for the network in use, as
  /// nesso-wifi would; "" puts it back to its fallback. Takes effect at once
  /// for setting(). False for an undeclared or device-wide key, a value of 64
  /// bytes or more, or when the network's settings would exceed 255 bytes of
  /// JSON. Call after begin().
  bool set_setting(const char *key, const char *value);

  /// BLE name advertised in setup mode: "Nesso-" + last 2 bytes of the MAC.
  /// Valid from construction, so it can be a setting's fallback.
  const char *device_name() const { return _device_name; }

  size_t count() const { return _count; }
  const Network &network(size_t i) const { return _list[i]; }
  /// Removes one saved network; false if it was not saved.
  bool forget(const char *ssid);
  void forget_all();

  /// Defaults: KEY1 confirms, KEY2 moves the highlight.
  void set_buttons(ExpanderPin confirm, ExpanderPin next) {
    _confirm = confirm;
    _next = next;
  }
  void set_boot_window(uint32_t ms) { _boot_window_ms = ms; }
  /// PNG shown at the top of the boot screen in place of the title, centred
  /// and scaled down to fit 60 px of height. The data must outlive this
  /// object (a const array does).
  void set_logo(const uint8_t *png, size_t len) {
    _logo = png;
    _logo_len = len;
  }
  void set_connect_timeout(uint32_t ms) { _connect_timeout_ms = ms; }

private:
  enum class Attempt { pending, ok, not_found, auth, timeout };

  void load();
  void remember(const Network &entry);
  void update(size_t i, const Network &entry);
  void schema_json(JsonDocument &doc) const;
  bool declare(const char *key, const char *label, const char *fallback,
               bool required, bool device);
  bool merge_settings(char (&json)[SETTINGS_MAX], JsonVariantConst changes,
                      bool device) const;
  void save_device_settings();
  void resolve_settings();
  bool boot_window();
  bool join(const Network &network);
  bool join_known();
  void setup_mode(const char *message);

  void start_attempt(const Network &network);
  Attempt poll_attempt();

  void ble_start();
  void ble_stop();
  void ble_status(const char *status);
  void ble_publish_scan(int n);
  void ble_publish_saved(size_t offset);

  bool pressed(ExpanderPin pin, bool &was);

  void draw_boot(float progress);
  void draw_message(const char *title, const char *line1,
                    const char *line2 = nullptr);
  void draw_setup(int highlight, const char *status);
  void push();
  lgfx::LovyanGFX &gfx() {
    return _use_canvas ? static_cast<lgfx::LovyanGFX &>(_canvas)
                       : static_cast<lgfx::LovyanGFX &>(_display);
  }

  lgfx::LGFX_Device &_display;
  NessoGestures _gestures;
  lgfx::LGFX_Sprite _canvas;
  bool _use_canvas = false;

  ExpanderPin _confirm = KEY1;
  ExpanderPin _next = KEY2;
  uint32_t _boot_window_ms = 2000;
  uint32_t _connect_timeout_ms = 15000;
  const uint8_t *_logo = nullptr;
  size_t _logo_len = 0;

  struct Declared {
    const char *key, *label, *fallback;
    bool required, device;
  };
  Declared _declared[MAX_SETTINGS] = {};
  size_t _n_declared = 0;
  char _values[MAX_SETTINGS][VALUE_MAX] = {};

  Network _list[MAX_NETWORKS] = {};
  uint8_t _slot[MAX_NETWORKS] = {}; // NVS record of each _list entry
  size_t _count = 0;
  Network _current = {};
  char _device_settings[SETTINGS_MAX] = {}; // JSON object, or ""
  char _device_name[16] = {};

  Network _attempt = {};
  uint32_t _attempt_start = 0;
  int _attempt_event_id = -1;

  bool _confirm_was = true, _next_was = true; // edge detection
  uint32_t _last_edge = 0;
  int _scroll = 0;
};
