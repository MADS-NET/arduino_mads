// Two screens (sensors, system), switched by swiping left/right. Swiping
// up/down opens the publish-rate picker for the screen's topic.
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

  /// Applies a gesture or a press of the confirm button. Returns true when
  /// the user saved a new rate into `sensors_hz` or `system_hz`.
  bool handle(NessoGestures::Gesture g, bool confirm, float &sensors_hz,
              float &system_hz);

  void draw(const SensorSample &s, const SystemSample &y, const PubStats &p,
            float sensors_hz, float system_hz);

private:
  enum class Screen { sensors, system };

  void header(const char *title, float rate, bool connected);
  void draw_sensors(const SensorSample &s, const PubStats &p);
  void draw_system(const SystemSample &y);
  void draw_picker(float current);

  lgfx::LGFX_Device &_display;
  lgfx::LGFX_Sprite _canvas;
  const char *_sensors_topic, *_system_topic;
  Screen _screen = Screen::sensors;
  bool _picking = false;
  int _choice = 0;
};
