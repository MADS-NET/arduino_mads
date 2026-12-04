// NessoGestures -- taps and swipes from the Nesso N1 touch panel, in the
// display's coordinates.
//
//   NessoTouch touch;
//   NessoGestures gestures(touch);      // display in setRotation(1)
//   ...
//   switch (gestures.poll()) {          // call at >= 30 Hz
//   case NessoGestures::Gesture::swipe_left: ...
//   case NessoGestures::Gesture::tap: use gestures.x(), gestures.y()
//   }
#pragma once

#include <Arduino_Nesso_N1.h>

class NessoGestures {
public:
  enum class Gesture { none, tap, swipe_left, swipe_right, swipe_up, swipe_down };

  /// `rotation` must match the display's setRotation().
  explicit NessoGestures(NessoTouch &touch, uint8_t rotation = 1)
      : _touch(touch), _rotation(rotation) {}

  /// Reports a gesture once, when the finger lifts.
  Gesture poll() {
    int16_t rx, ry;
    const bool down = _touch.read(rx, ry);
    if (down) {
      int16_t x, y;
      to_screen(rx, ry, x, y);
      if (!_down) {
        _down = true;
        _x0 = x;
        _y0 = y;
        _t0 = millis();
      }
      _x1 = x;
      _y1 = y;
      return Gesture::none;
    }
    if (!_down)
      return Gesture::none;
    _down = false;

    const int dx = _x1 - _x0, dy = _y1 - _y0;
    const int adx = abs(dx), ady = abs(dy);
    if (adx < TAP_SLOP && ady < TAP_SLOP)
      return (millis() - _t0) < TAP_MS ? Gesture::tap : Gesture::none;
    if (adx >= ady && adx >= SWIPE_MIN)
      return dx < 0 ? Gesture::swipe_left : Gesture::swipe_right;
    if (ady > adx && ady >= SWIPE_MIN)
      return dy < 0 ? Gesture::swipe_up : Gesture::swipe_down;
    return Gesture::none;
  }

  /// True while a finger is on the panel (as of the last poll()).
  bool touching() const { return _down; }

  /// Where the last gesture started (for a tap, where it happened).
  int16_t x() const { return _x0; }
  int16_t y() const { return _y0; }

private:
  static constexpr int TAP_SLOP = 12;    // px of wobble still counted as a tap
  static constexpr int SWIPE_MIN = 30;   // px of travel to count as a swipe
  static constexpr uint32_t TAP_MS = 500;
  static constexpr int16_t PANEL_W = 135, PANEL_H = 240; // portrait panel

  // The FT6336 reports in the panel's native portrait frame.
  void to_screen(int16_t rx, int16_t ry, int16_t &x, int16_t &y) const {
    switch (_rotation & 3) {
    case 0: x = rx; y = ry; break;
    case 1: x = ry; y = PANEL_W - 1 - rx; break;
    case 2: x = PANEL_W - 1 - rx; y = PANEL_H - 1 - ry; break;
    default: x = PANEL_H - 1 - ry; y = rx; break;
    }
  }

  NessoTouch &_touch;
  uint8_t _rotation;
  bool _down = false;
  int16_t _x0 = 0, _y0 = 0, _x1 = 0, _y1 = 0;
  uint32_t _t0 = 0;
};
