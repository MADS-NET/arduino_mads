#include "ui.h"

#include <WiFi.h>

namespace {

constexpr uint16_t BG = 0x0841, FG = TFT_WHITE, DIM = 0x8410, ACCENT = 0xFE60;
constexpr uint16_t GOOD = 0x2E89, WARN = 0xFC00, BAD = 0xE8E4;
constexpr int W = 240;

constexpr int N_SENSOR = sizeof(SENSOR_RATES) / sizeof(SENSOR_RATES[0]);
constexpr int N_SYSTEM = sizeof(SYSTEM_RATES) / sizeof(SYSTEM_RATES[0]);
constexpr int N_QUEUE = sizeof(QUEUE_SIZES) / sizeof(QUEUE_SIZES[0]);

int nearest(const float *rates, int n, float hz) {
  int best = 0;
  for (int i = 1; i < n; ++i)
    if (fabsf(rates[i] - hz) < fabsf(rates[best] - hz))
      best = i;
  return best;
}

void hz_text(char *buf, size_t n, float hz) { snprintf(buf, n, "%g Hz", hz); }

const char *const TITLES[] = {"SENSORS", "SYSTEM", "MADS", "LINK"};

void duration_text(char *buf, size_t n, uint32_t minutes) {
  snprintf(buf, n, "%luh%02lu", (unsigned long)(minutes / 60),
           (unsigned long)(minutes % 60));
}

// One labelled Font2 row, with an optional note on the right; y moves down.
void row(lgfx::LGFX_Sprite &g, int &y, int x, const char *label,
         const char *value, uint16_t color, const char *note) {
  g.setTextDatum(textdatum_t::top_left);
  g.setTextColor(DIM);
  if (label)
    g.drawString(label, 6, y);
  g.setTextColor(color);
  g.drawString(value, x, y);
  if (note) {
    g.setTextDatum(textdatum_t::top_right);
    g.setTextColor(DIM);
    g.drawString(note, W - 6, y);
  }
  y += 17;
}

} // namespace

Ui::Choices Ui::choices() const {
  switch (_screen) {
  case Screen::sensors: return {SENSOR_RATES, N_SENSOR};
  case Screen::system: return {SYSTEM_RATES, N_SYSTEM};
  default: return {QUEUE_SIZES, N_QUEUE}; // the link screen
  }
}

float Ui::current(const Settings &s) const {
  switch (_screen) {
  case Screen::sensors: return s.sensors_hz;
  case Screen::system: return s.system_hz;
  default: return float(s.queue);
  }
}

bool Ui::room_scan_requested() {
  const bool r = _room_scan_request;
  _room_scan_request = false;
  return r;
}

void Ui::show_rooms(const RoomEntry *rooms, int n, const char *current) {
  strlcpy(_room_current, current, sizeof(_room_current));
  _n_rooms = 0;
  _room_sel = 0;
  bool heard = false;
  for (int i = 0; i < n && i < MAX_ROOMS; ++i) {
    _rooms[_n_rooms] = rooms[i];
    if (strcmp(rooms[i].room, current) == 0) {
      heard = true;
      _room_sel = _n_rooms;
    }
    ++_n_rooms;
  }
  if (*current && !heard) { // keep it on the list, flagged as not heard
    RoomEntry &e = _rooms[_n_rooms];
    strlcpy(e.room, current, sizeof(e.room));
    e.ip[0] = '\0';
    e.encrypted = false;
    _room_sel = _n_rooms++;
  }
  _room_scroll = 0;
  _room_mode = RoomMode::list;
}

bool Ui::room_chosen(char *out, size_t cap) {
  if (!_room_choice_ready)
    return false;
  _room_choice_ready = false;
  strlcpy(out, _rooms[_room_sel].room, cap);
  return true;
}

float nearest_sensor_rate(float hz) {
  return SENSOR_RATES[nearest(SENSOR_RATES, N_SENSOR, hz)];
}

bool Ui::handle(NessoGestures::Gesture g, bool confirm, Settings &s) {
  using G = NessoGestures::Gesture;
  const Choices c = choices();

  if (_room_mode == RoomMode::scanning)
    return false; // the scan blocks the loop anyway
  if (_room_mode == RoomMode::list) {
    // As in WiFi setup: swipes move the highlight, yellow switches.
    if (g == G::swipe_up && _room_sel > 0)
      --_room_sel;
    else if (g == G::swipe_down && _room_sel < _n_rooms - 1)
      ++_room_sel;
    else if (g == G::swipe_left || g == G::swipe_right)
      _room_mode = RoomMode::off;
    else if (confirm && _n_rooms > 0) {
      const RoomEntry &e = _rooms[_room_sel];
      if (e.encrypted)
        return false; // cannot be used: stay on the list
      _room_choice_ready = strcmp(e.room, _room_current) != 0;
      _room_mode = RoomMode::off;
    }
    return false;
  }

  if (!_picking) {
    const int i = int(_screen);
    if (g == G::swipe_left)
      _screen = Screen((i + 1) % SCREENS);
    else if (g == G::swipe_right)
      _screen = Screen((i + SCREENS - 1) % SCREENS);
    else if (g == G::swipe_up && _screen == Screen::mads) {
      _room_mode = RoomMode::scanning;
      _room_scan_request = true;
    } else if (g == G::tap && _screen == Screen::link) {
      s.wifi_sleep = !s.wifi_sleep;
      return true;
    } else if ((g == G::swipe_up || g == G::swipe_down) &&
               _screen != Screen::mads) {
      _picking = true;
      _choice = nearest(c.values, c.n, current(s));
    }
    return false;
  }

  if (_screen == Screen::sensors && _sensors_locked) { // the broker decides
    if (g == G::swipe_left || g == G::swipe_right || g == G::tap || confirm)
      _picking = false;
    return false;
  }

  if (g == G::swipe_up && _choice > 0) // up = faster, or a bigger queue
    --_choice;
  else if (g == G::swipe_down && _choice < c.n - 1)
    ++_choice;
  else if (g == G::swipe_left || g == G::swipe_right)
    _picking = false; // cancel
  else if (g == G::tap || confirm) {
    _picking = false;
    const float v = c.values[_choice];
    if (_screen == Screen::sensors)
      s.sensors_hz = v;
    else if (_screen == Screen::system)
      s.system_hz = v;
    else
      s.queue = uint32_t(v);
    return true;
  }
  return false;
}

void Ui::draw(const SensorSample &s, const SystemSample &y, const PubStats &p,
              const MadsInfo &m, const Settings &set) {
  const bool sensors = _screen == Screen::sensors;
  _canvas.fillScreen(BG);
  header(TITLES[int(_screen)],
         sensors                      ? set.sensors_hz
         : _screen == Screen::system ? set.system_hz
                                      : -1,
         p.connected);
  if (_picking && sensors && _sensors_locked)
    draw_locked_picker(set.sensors_hz, m.period_ms);
  else if (_picking)
    draw_picker(current(set));
  else if (sensors)
    draw_sensors(s, p);
  else if (_screen == Screen::system)
    draw_system(y);
  else if (_screen == Screen::link)
    draw_link(set, p);
  else if (_room_mode != RoomMode::off)
    draw_rooms();
  else
    draw_mads(m);
  _canvas.pushSprite(0, 0);
}

void Ui::header(const char *title, float rate, bool connected) {
  auto &g = _canvas;
  g.setTextDatum(textdatum_t::top_left);
  g.setFont(&fonts::FreeSansBold9pt7b);
  g.setTextColor(FG);
  g.drawString(title, 6, 2);
  // Page dots: which of the screens this is.
  for (int i = 0; i < SCREENS; ++i)
    g.fillCircle(112 + 10 * i, 11, 3, i == int(_screen) ? FG : DIM);

  if (rate >= 0) {
    char buf[16];
    hz_text(buf, sizeof(buf), rate);
    g.setFont(&fonts::Font2);
    g.setTextDatum(textdatum_t::top_right);
    g.setTextColor(ACCENT);
    g.drawString(buf, W - 18, 3);
  }
  g.fillCircle(W - 8, 11, 4, connected ? GOOD : BAD); // MADS link
  g.drawFastHLine(0, 22, W, DIM);
}

void Ui::draw_sensors(const SensorSample &s, const PubStats &p) {
  auto &g = _canvas;
  char buf[24];
  static const int COL[3] = {100, 166, 232}; // right edges of x, y, z
  g.setFont(&fonts::Font2);

  g.setTextColor(DIM);
  g.setTextDatum(textdatum_t::top_right);
  for (int i = 0; i < 3; ++i)
    g.drawString(i == 0 ? "x" : i == 1 ? "y" : "z", COL[i], 25);
  g.setTextDatum(textdatum_t::top_left);
  g.drawString("acc g", 6, 41);
  g.drawString("gyr /s", 6, 59);

  g.setTextColor(FG);
  g.setTextDatum(textdatum_t::top_right);
  for (int i = 0; i < 3; ++i) {
    snprintf(buf, sizeof(buf), "%+.3f", s.acc[i]);
    g.drawString(buf, COL[i], 41);
    snprintf(buf, sizeof(buf), "%+.1f", s.gyr[i]);
    g.drawString(buf, COL[i], 59);
  }

  g.drawFastHLine(0, 79, W, DIM);
  struct Cell { const char *name; int value; };
  const Cell cells[6] = {{"D1", s.d1},     {"D2", s.adc[0]}, {"D3", s.adc[1]},
                         {"G0", s.adc[2]}, {"G1", s.adc[3]}, {nullptr, 0}};
  for (int i = 0; i < 5; ++i) {
    const int x = (i % 3) * 78, y = 84 + (i / 3) * 18;
    g.setTextDatum(textdatum_t::top_left);
    g.setTextColor(DIM);
    g.drawString(cells[i].name, x + 6, y);
    g.setTextDatum(textdatum_t::top_right);
    g.setTextColor(FG);
    snprintf(buf, sizeof(buf), "%d", cells[i].value);
    g.drawString(buf, x + 72, y);
  }

  g.setFont(&fonts::Font0);
  g.setTextDatum(textdatum_t::bottom_left);
  g.setTextColor(DIM);
  snprintf(buf, sizeof(buf), "sent %.1f Hz", p.sensors_hz);
  g.drawString(buf, 6, 134);
  g.setTextDatum(textdatum_t::bottom_right);
  snprintf(buf, sizeof(buf), "failed %lu", (unsigned long)p.failures);
  g.drawString(buf, W - 6, 134);
}

void Ui::draw_system(const SystemSample &y) {
  auto &g = _canvas;
  char buf[48];

  // Battery: big percentage, gauge, state.
  g.setFont(&fonts::FreeSansBold12pt7b);
  g.setTextDatum(textdatum_t::top_left);
  const uint16_t level = y.soc > 50 ? GOOD : y.soc > 20 ? WARN : BAD;
  g.setTextColor(level);
  snprintf(buf, sizeof(buf), "%u%%", y.soc);
  g.drawString(buf, 6, 28);
  g.drawRect(76, 31, 64, 20, FG);
  g.fillRect(140, 37, 3, 8, FG);
  g.fillRect(78, 33, 60 * y.soc / 100, 16, level);

  g.setFont(&fonts::Font2);
  g.setTextDatum(textdatum_t::top_right);
  g.setTextColor(FG);
  snprintf(buf, sizeof(buf), "%.2f V", y.voltage);
  g.drawString(buf, W - 6, 26);
  g.setTextColor(strcmp(y.charge, "not_charging") ? ACCENT : DIM);
  g.drawString(y.usb ? y.charge : "on battery", W - 6, 42);

  g.setTextDatum(textdatum_t::top_left);
  g.setTextColor(FG);
  char eta[12] = "";
  if (y.ttf_min != 0xFFFF && y.current > 0)
    duration_text(eta, sizeof(eta), y.ttf_min);
  else if (y.tte_min != 0xFFFF)
    duration_text(eta, sizeof(eta), y.tte_min);
  snprintf(buf, sizeof(buf), "%+d mA  %+d mW  %s %s", int(y.current * 1000),
           y.power_mw, !*eta ? "" : y.current > 0 ? "full in" : "left", eta);
  g.drawString(buf, 6, 60);

  snprintf(buf, sizeof(buf), "chip %.0f  imu %.0f  gauge %.0f  C", y.temp_chip,
           y.temp_imu, y.temp_gauge);
  g.drawString(buf, 6, 78);

  snprintf(buf, sizeof(buf), "%s  %d dBm  ch %u", WiFi.SSID().c_str(), y.rssi,
           y.channel);
  g.drawString(buf, 6, 96);
  snprintf(buf, sizeof(buf), "%s   up %luh%02lum",
           WiFi.localIP().toString().c_str(),
           (unsigned long)(y.uptime_s / 3600),
           (unsigned long)(y.uptime_s / 60 % 60));
  g.drawString(buf, 6, 114);
}

void Ui::draw_picker(float current) {
  auto &g = _canvas;
  const Choices c = choices();
  const bool queue = _screen == Screen::link;
  char buf[48]; // topic names can be long
  auto text = [&](float v) {
    if (queue)
      snprintf(buf, sizeof(buf), "%g", v);
    else
      hz_text(buf, sizeof(buf), v);
    return buf;
  };

  g.setTextDatum(textdatum_t::middle_center);
  g.setFont(&fonts::Font2);
  g.setTextColor(DIM);
  if (queue)
    strlcpy(buf, "sensors queue, samples", sizeof(buf));
  else
    snprintf(buf, sizeof(buf), "%s publish rate",
             _screen == Screen::sensors ? _sensors_topic : _system_topic);
  g.drawString(buf, W / 2, 32);
  if (_choice > 0)
    g.drawString(text(c.values[_choice - 1]), W / 2, 50);
  if (_choice < c.n - 1)
    g.drawString(text(c.values[_choice + 1]), W / 2, 104);
  g.setFont(&fonts::FreeSansBold18pt7b);
  g.setTextColor(c.values[_choice] == current ? FG : ACCENT);
  g.drawString(text(c.values[_choice]), W / 2, 77);

  g.setFont(&fonts::Font0);
  g.setTextColor(DIM);
  g.drawString("up/down: change   tap/yellow: save", W / 2, 120);
  g.drawString("left/right: cancel", W / 2, 130);
}

void Ui::draw_locked_picker(float current, uint32_t period_ms) {
  auto &g = _canvas;
  char buf[48];
  g.setTextDatum(textdatum_t::middle_center);
  g.setFont(&fonts::Font2);
  g.setTextColor(DIM);
  snprintf(buf, sizeof(buf), "%s publish rate", _sensors_topic);
  g.drawString(buf, W / 2, 32);
  g.setFont(&fonts::FreeSansBold18pt7b);
  g.setTextColor(WARN);
  hz_text(buf, sizeof(buf), current);
  g.drawString(buf, W / 2, 66);
  g.setFont(&fonts::Font2);
  g.setTextColor(FG);
  snprintf(buf, sizeof(buf), "set by the broker: period %lu ms",
           (unsigned long)period_ms);
  g.drawString(buf, W / 2, 98);
  g.setFont(&fonts::Font0);
  g.setTextColor(DIM);
  g.drawString("tap, yellow or left/right: close", W / 2, 124);
}

void Ui::draw_mads(const MadsInfo &m) {
  auto &g = _canvas;
  char buf[64];
  g.setFont(&fonts::Font2);
  constexpr int X = 58;
  int y = 27;

  row(g, y, X, "agent", m.agent, FG, nullptr);
  // How the broker was found goes on the room row: the broker row needs its
  // full width for addresses like 192.168.100.200:9092.
  const bool by_room = strcmp(m.via, "room") == 0;
  row(g, y, X, "room", *m.room ? m.room : "not set", *m.room ? FG : DIM,
      *m.room ? (by_room ? "in use" : "not used") : nullptr);
  if (*m.broker) {
    snprintf(buf, sizeof(buf), "%s:%u", m.broker, m.port);
    row(g, y, X, "broker", buf, FG, nullptr);
  } else {
    row(g, y, X, "broker", "none found", WARN, nullptr);
  }
  // Topics: accent when the broker's pub_topic renamed them.
  const uint16_t tc = m.topics_from_settings ? ACCENT : FG;
  const char *source = m.topics_from_settings ? "mads.ini" : "default";
  row(g, y, X, "topics", _sensors_topic, tc, source);
  row(g, y, X, nullptr, _system_topic, tc, nullptr);
  if (m.period_ms) {
    snprintf(buf, sizeof(buf), "period %lu ms (mads.ini)",
             (unsigned long)m.period_ms);
    row(g, y, X, "rate", buf, WARN, nullptr);
  } else {
    row(g, y, X, "rate", "set on this Nesso", DIM, nullptr);
  }
}

void Ui::draw_link(const Settings &set, const PubStats &p) {
  auto &g = _canvas;
  char buf[32], note[24];
  g.setFont(&fonts::Font2);
  constexpr int X = 82;
  int y = 27;

  row(g, y, X, "WiFi sleep", set.wifi_sleep ? "on" : "off",
      set.wifi_sleep ? FG : ACCENT,
      set.wifi_sleep ? "saves power" : "fastest recovery");
  if (set.queue) {
    snprintf(buf, sizeof(buf), "%lu samples", (unsigned long)set.queue);
    snprintf(note, sizeof(note), "%.1f s", set.queue / set.sensors_hz);
    row(g, y, X, "queue", buf, FG, note);
  } else {
    row(g, y, X, "queue", "none", DIM, "stalls lose data");
  }
  snprintf(buf, sizeof(buf), "%lu", (unsigned long)p.queued);
  snprintf(note, sizeof(note), "peak %lu", (unsigned long)p.queue_peak);
  row(g, y, X, "queued", buf, FG, note);
  snprintf(buf, sizeof(buf), "%lu", (unsigned long)p.dropped);
  row(g, y, X, "dropped", buf, p.dropped ? WARN : FG, "samples");

  g.setFont(&fonts::Font0);
  g.setTextDatum(textdatum_t::middle_center);
  g.setTextColor(DIM);
  g.drawString("tap: WiFi sleep on/off", W / 2, 116);
  g.drawString("up/down: queue size", W / 2, 127);
}

void Ui::draw_rooms() {
  auto &g = _canvas;
  g.setFont(&fonts::Font2);
  if (_room_mode == RoomMode::scanning || _n_rooms == 0) {
    g.setTextDatum(textdatum_t::middle_center);
    g.setTextColor(FG);
    g.drawString(_room_mode == RoomMode::scanning ? "Looking for MADS rooms..."
                                                  : "No rooms heard here",
                 W / 2, 62);
    g.setTextColor(DIM);
    g.drawString(_room_mode == RoomMode::scanning
                     ? "listening for 3 s"
                     : "left/right: back",
                 W / 2, 84);
    return;
  }

  constexpr int Y0 = 26, ROW = 20, ROWS = 4;
  if (_room_sel < _room_scroll)
    _room_scroll = _room_sel;
  if (_room_sel >= _room_scroll + ROWS)
    _room_scroll = _room_sel - ROWS + 1;
  for (int r = 0; r < ROWS && _room_scroll + r < _n_rooms; ++r) {
    const int i = _room_scroll + r, y = Y0 + r * ROW;
    const RoomEntry &e = _rooms[i];
    const bool sel = i == _room_sel;
    if (sel)
      g.fillRoundRect(2, y - 1, W - 4, ROW - 2, 3, ACCENT);
    if (strcmp(e.room, _room_current) == 0) // the room this network uses
      g.fillCircle(9, y + 8, 3, sel ? TFT_BLACK : GOOD);
    g.setTextDatum(textdatum_t::top_left);
    g.setTextColor(sel ? TFT_BLACK : FG);
    g.drawString(e.room, 18, y + 1);
    g.setTextDatum(textdatum_t::top_right);
    g.setTextColor(sel ? TFT_BLACK : e.ip[0] && !e.encrypted ? DIM : WARN);
    g.drawString(e.encrypted ? "CURVE" : e.ip[0] ? e.ip : "not heard", W - 8,
                 y + 1);
  }
  g.setFont(&fonts::Font0);
  g.setTextDatum(textdatum_t::middle_center);
  g.setTextColor(DIM);
  g.drawString("up/down: choose   yellow: switch", W / 2, 116);
  g.drawString("left/right: back", W / 2, 127);
}
