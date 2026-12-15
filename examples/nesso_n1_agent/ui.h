// Four screens (sensors, system, MADS, link), cycled by swiping left/right.
// On the first two, swiping up/down opens the publish-rate picker for that
// topic; on the MADS screen, swiping up opens the room picker; on the link
// screen, a tap toggles WiFi sleep and swiping up/down opens the queue-size
// picker.
#pragma once

#include "telemetry.h"
#include <NessoGestures.h>

struct PubStats {
  float sensors_hz; // measured over the last second
  uint32_t failures; // publishes that returned false, since boot
  bool connected;    // MADS PUB link up
  uint32_t queued, queue_peak, dropped; // the onboard queue: see sample_queue.h
};

constexpr float SENSOR_RATES[] = {400, 200, 100, 50, 25, 20, 10, 5, 2, 1};
constexpr float SYSTEM_RATES[] = {1, 0.5f, 0.2f, 0.1f};
/// Onboard queue sizes, in samples, largest first (up = more). 0 keeps only
/// a few ms of slack, so a network stall loses samples.
constexpr float QUEUE_SIZES[] = {1000, 500, 200, 100, 0};

/// What the user changes on screen: handle() edits it, draw() shows it.
struct Settings {
  float sensors_hz, system_hz;
  uint32_t queue;  // samples
  bool wifi_sleep; // WiFi modem sleep: less power, slower recovery
};

/// The SENSOR_RATES entry closest to `hz` (by absolute difference).
float nearest_sensor_rate(float hz);

/// One MADS room heard on the network, for the room picker.
struct RoomEntry {
  char room[40];
  char ip[16];    // the broker's address; "" for the current room, unheard
  bool encrypted; // runs --crypto: this sketch cannot use it
};

/// What the MADS screen shows; filled in by the sketch.
struct MadsInfo {
  const char *agent;         // the mads.ini section this agent reads
  const char *room;          // discovery room setting, "" if none
  const char *broker;        // address in use, "" if none was found
  uint16_t port;             // its settings port
  const char *via;           // how it was found: room, address or none
  bool topics_from_settings; // pub_topic came from the broker's mads.ini
  uint32_t period_ms;        // the broker's `period`, 0 if it sets none
};

class Ui {
public:
  /// The topic names label the rate picker.
  Ui(lgfx::LGFX_Device &display, const char *sensors_topic,
     const char *system_topic)
      : _display(display), _canvas(&display), _sensors_topic(sensors_topic),
        _system_topic(system_topic) {}

  void begin() { _canvas.createSprite(240, 135); }

  /// True while a picker is open (the confirm button then chooses).
  bool picking() const { return _picking || _room_mode != RoomMode::off; }

  // The room picker. The UI does no networking: it asks for a scan, the
  // sketch hands it the rooms heard, and takes back the one chosen.
  static constexpr int MAX_ROOMS = 8;
  /// True once each time the user opens the room picker: scan now.
  bool room_scan_requested();
  /// The scan's result; `current` is this network's room setting ("" none).
  void show_rooms(const RoomEntry *rooms, int n, const char *current);
  /// True once when the user confirms a room other than the current one.
  bool room_chosen(char *out, size_t cap);

  /// While true (the broker sets `period`), the sensors picker only explains.
  void lock_sensors_rate(bool locked) { _sensors_locked = locked; }

  /// Applies a gesture or a press of the confirm button. Returns true when
  /// the user changed something in `s` (to be applied and saved).
  bool handle(NessoGestures::Gesture g, bool confirm, Settings &s);

  void draw(const SensorSample &s, const SystemSample &y, const PubStats &p,
            const MadsInfo &m, const Settings &set);

private:
  enum class Screen { sensors, system, mads, link };
  static constexpr int SCREENS = 4;
  struct Choices {
    const float *values;
    int n;
  };

  Choices choices() const;                 // what this screen's picker offers
  float current(const Settings &s) const;  // and the value it starts from
  void header(const char *title, float rate, bool connected); // rate < 0: none
  void draw_sensors(const SensorSample &s, const PubStats &p);
  void draw_system(const SystemSample &y);
  void draw_picker(float current);
  void draw_locked_picker(float current, uint32_t period_ms);
  void draw_mads(const MadsInfo &m);
  void draw_rooms();
  void draw_link(const Settings &set, const PubStats &p);

  lgfx::LGFX_Device &_display;
  lgfx::LGFX_Sprite _canvas;
  const char *_sensors_topic, *_system_topic;
  Screen _screen = Screen::sensors;
  bool _picking = false;
  bool _sensors_locked = false;
  enum class RoomMode { off, scanning, list };
  RoomMode _room_mode = RoomMode::off;
  bool _room_scan_request = false, _room_choice_ready = false;
  RoomEntry _rooms[MAX_ROOMS + 1]; // + the current room if it was not heard
  int _n_rooms = 0, _room_sel = 0, _room_scroll = 0;
  char _room_current[40] = "";
  int _choice = 0;
};
