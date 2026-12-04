// Three screens (sensors, system, MADS), cycled by swiping left/right. On the
// first two, swiping up/down opens the publish-rate picker for that topic.
#pragma once

#include "telemetry.h"
#include <NessoGestures.h>

struct PubStats {
  float sensors_hz; // measured over the last second
  uint32_t failures; // publishes that returned false, since boot
  bool connected;    // MADS PUB link up
};

constexpr float SENSOR_RATES[] = {400, 200, 100, 50, 25, 20, 10, 5, 2, 1};
constexpr float SYSTEM_RATES[] = {1, 0.5f, 0.2f, 0.1f};

/// The SENSOR_RATES entry closest to `hz` (by absolute difference).
float nearest_sensor_rate(float hz);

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

  /// True while the rate picker is open (the confirm button then saves).
  bool picking() const { return _picking; }

  /// While true (the broker sets `period`), the sensors picker only explains.
  void lock_sensors_rate(bool locked) { _sensors_locked = locked; }

  /// Applies a gesture or a press of the confirm button. Returns true when
  /// the user saved a new rate into `sensors_hz` or `system_hz`.
  bool handle(NessoGestures::Gesture g, bool confirm, float &sensors_hz,
              float &system_hz);

  void draw(const SensorSample &s, const SystemSample &y, const PubStats &p,
            const MadsInfo &m, float sensors_hz, float system_hz);

private:
  enum class Screen { sensors, system, mads };
  static constexpr int SCREENS = 3;

  void header(const char *title, float rate, bool connected); // rate < 0: none
  void draw_sensors(const SensorSample &s, const PubStats &p);
  void draw_system(const SystemSample &y);
  void draw_picker(float current);
  void draw_locked_picker(float current, uint32_t period_ms);
  void draw_mads(const MadsInfo &m);

  lgfx::LGFX_Device &_display;
  lgfx::LGFX_Sprite _canvas;
  const char *_sensors_topic, *_system_topic;
  Screen _screen = Screen::sensors;
  bool _picking = false;
  bool _sensors_locked = false;
  int _choice = 0;
};
