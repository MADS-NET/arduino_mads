// Arduino Nesso N1 as a MADS agent.
//
// * WiFi via NessoWiFiManager: the last used of up to 20 saved networks, or
//   setup mode (yellow button within 2 s of boot, or nothing saved yet) to
//   pick a saved one on screen or provision a new one with `nesso-wifi`.
// * The MADS broker is found per network, through settings stored with it:
//   a discovery room (the broker's UDP advertisement), an address and port,
//   or both, in which case the room is tried first and the address is the
//   fallback. `nesso-wifi` asks for them when adding a network and edits
//   them later (saved-networks menu, or `--edit SSID --set room=lab`).
// * The agent's name, which is also its mads.ini section and the root of its
//   topics, is the board's name (`Nesso-XXXX`, as shown in WiFi setup) unless
//   one is set with `nesso-wifi --set name=...`; it is the same on every
//   network.
// * Publishes IMU and GPIO readings on `<name>/sensors` (default 100 Hz, max
//   400 Hz, which sends several samples per message: see batch_to_json())
//   and battery, temperatures, WiFi and system state on `<name>/system`
//   (default and max 1 Hz). A `pub_topic` string in this agent's mads.ini
//   section replaces the `<name>` root.
// * Your own inputs (GPIO, QWIIC, Grove) go in user_inputs.cpp.
// * The buzzer plays two rising tones when the broker link comes up, two
//   falling ones when it goes down.
// * The green LED blips once for each `<name>/system` message the broker
//   took, so it blinks at the system rate while the link is up.
// * Display: swipe left/right through the sensors, system, MADS and link
//   screens; on the first two, swipe up/down to pick that topic's publish
//   rate (saved across reboots); on the MADS screen, swipe up to pick a room
//   among those heard on the network (saved for this network; the board
//   restarts). A `period` (ms) in this agent's mads.ini section forces the
//   sensors rate to the listed one nearest 1/period instead.
// * Link screen (settings saved across reboots): tap to turn WiFi modem
//   sleep off, which costs power but recovers from lost packets faster, and
//   swipe up/down for the onboard queue: samples taken while the network
//   holds a publish up (a lost TCP segment costs ~1 s) wait there and go out
//   late, in order, instead of being lost. See sample_queue.h.
//
// Needs, besides this library: Arduino_Nesso_N1 (from Library Manager) and
// NessoWiFiManager (extras/NessoWiFiManager in this repository):
//
//   arduino-cli compile --fqbn esp32:esp32:arduino_nesso_n1 \
//     --library . --library extras/NessoWiFiManager examples/nesso_n1_agent
#ifndef ARDUINO_ARDUINO_NESSO_N1
#error "This sketch is for the Arduino Nesso N1 (esp32:esp32:arduino_nesso_n1)"
#endif

#include "logo.h"
#include "sample_queue.h"
#include "telemetry.h"
#include "ui.h"
#include "user_inputs.h"
#include <MadsUnoAgent.h>
#include <NessoWiFiManager.h>
#include <Preferences.h>
#include <atomic>

// The agent's name (its mads.ini section, and the topics' root unless
// pub_topic overrides it): the `name` device setting. Set in setup().
const char *g_agent_name = "";
// Filled by set_topics(); stable buffers, as publish() and the UI keep them.
// Room for a 63-byte name (the setting's limit) and "/sensors".
char g_sensors_topic[72], g_system_topic[72];
// Set by the publisher from the broker's settings, read by the UI.
std::atomic<bool> g_topics_from_settings{false};
std::atomic<uint32_t> g_period_ms{0}; // the broker's `period`, 0 if none
#define CONFIRM_BUTTON KEY1 // the yellow one
#define NEXT_BUTTON KEY2    // moves the highlight in WiFi setup

NessoDisplay display;
NessoTouch touch;
NessoGestures gestures(touch);
NessoWiFiManager wifi(display, touch);
Ui ui(display, g_sensors_topic, g_system_topic);
Mads::Agent agent;

// The broker in use, and how it was found (reported on <name>/system).
const char *g_broker = "";
char g_broker_ip[16] = "";
uint16_t g_broker_port = 0;
const char *g_broker_via = "none";

constexpr uint32_t SCREEN_TIMEOUT_MS = 30000;
constexpr uint32_t BLIP_MS = 30;    // LED on-time per system publish
std::atomic<bool> g_blip{false};    // set by the publisher, consumed by loop()
std::atomic<bool> g_screen_on{true};
// With no queue, the slack kept anyway: what publishing in line with the
// reads used to make up for before skipping ahead, and at 400 Hz what the
// IMU's FIFO used to hold through a stall (~0.36 s).
constexpr uint32_t CATCH_UP_US = 20000;
constexpr size_t FIFO_SAMPLES = 144;
constexpr uint32_t BATCH_PERIOD_US = 10000; // 400 Hz: ~4 samples a message

// User settings, written by the UI and read by the tasks; saved in NVS.
std::atomic<uint32_t> g_sensors_mhz{100000}, g_system_mhz{1000}; // rates
std::atomic<uint32_t> g_queue{0};     // onboard queue size, samples
std::atomic<bool> g_wifi_sleep{true}; // the core's default

// Latest samples and stats, handed from the tasks to the UI.
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
SensorSample g_sensors = {};
SystemSample g_system = {};
PubStats g_stats = {};

SampleQueue sample_queue;
TaskHandle_t g_publisher_task = nullptr; // woken by the sampler

void load_settings() {
  Preferences p;
  if (!p.begin("n1agent", true))
    return; // first boot: keep the defaults
  g_sensors_mhz = p.getUInt("sensors", g_sensors_mhz);
  g_system_mhz = p.getUInt("system", g_system_mhz);
  g_queue = min(p.getUInt("queue", 0), uint32_t(QUEUE_SIZES[0]));
  g_wifi_sleep = p.getBool("wifisleep", true);
  p.end();
}

void save_settings() {
  Preferences p;
  p.begin("n1agent", false);
  if (!g_period_ms) // a rate forced by the broker is not the user's choice
    p.putUInt("sensors", g_sensors_mhz);
  p.putUInt("system", g_system_mhz);
  p.putUInt("queue", g_queue);
  p.putBool("wifisleep", g_wifi_sleep);
  p.end();
}

Settings settings() {
  return {g_sensors_mhz / 1000.0f, g_system_mhz / 1000.0f, g_queue,
          g_wifi_sleep};
}

void set_topics(const char *prefix) {
  snprintf(g_sensors_topic, sizeof(g_sensors_topic), "%s/sensors", prefix);
  snprintf(g_system_topic, sizeof(g_system_topic), "%s/system", prefix);
}

// The user's fields (user_inputs.cpp), with the I2C bus held for them.
void add_user_inputs(JsonDocument &doc, bool system) {
  I2cGuard bus;
  JsonObject msg = doc.as<JsonObject>();
  system ? user_inputs.system(msg) : user_inputs.sensors(msg);
}

// Reads the IMU and GPIO on schedule into the onboard queue. Above the
// publisher's priority, so a publish held up by the network (or a display
// refresh) never delays a sample.
void sampler(void *) {
  SensorSample batch[MAX_BATCH];
  bool fifo_on = false;
  uint32_t seq = 0; // next FIFO sample's index, lost ones included
  size_t tried = 0; // the queue size last asked for
  uint32_t next = micros();

  for (;;) {
    // 400 Hz streams through the IMU's FIFO, several samples per message; the
    // lower rates read the IMU directly and send one sample per message.
    const bool batch_mode = g_sensors_mhz >= 400000;
    if (batch_mode != fifo_on) {
      sensor_fifo(batch_mode);
      fifo_on = batch_mode;
      seq = 0;
    }
    const uint32_t period =
        batch_mode ? BATCH_PERIOD_US : 1000000000ULL / g_sensors_mhz;
    // No queue still keeps what in-line publishing did (see CATCH_UP_US),
    // so short hiccups lose nothing.
    const size_t want = batch_mode ? max<size_t>(g_queue, FIFO_SAMPLES)
                        : g_queue  ? g_queue.load()
                                   : max<size_t>(1, CATCH_UP_US / period);
    if (want != tried) {
      tried = want;
      if (!sample_queue.resize(want)) { // keep the old one, and say so
        Serial.printf("No memory for a %u-sample queue\n", unsigned(want));
        g_queue = 0; // always fits; the screen then shows what is in effect
      }
    }

    if (int32_t(micros() - next) >= 0) {
      if (batch_mode) {
        // Drained every pass, so the FIFO holds only fresh samples (the last
        // was taken about now) and never overflows; a full queue drops its
        // oldest instead, leaving a gap in seq.
        uint32_t lost = 0;
        const size_t n = read_sensor_batch(batch, MAX_BATCH, lost);
        seq += lost; // every lost sample precedes batch[0]
        sample_queue.add_dropped(lost);
        const uint32_t ms = millis();
        for (size_t i = 0; i < n; ++i)
          sample_queue.push({batch[i],
                             ms - uint32_t((n - 1 - i) * FIFO_DT_MS + 0.5f),
                             seq++, true});
        if (n) {
          portENTER_CRITICAL(&g_mux);
          g_sensors = batch[n - 1];
          portEXIT_CRITICAL(&g_mux);
        }
        // A full read means more is waiting (after a stall): read again now.
        next = micros() + (n == MAX_BATCH ? 0 : period);
      } else {
        SensorSample s;
        read_sensors(s);
        sample_queue.push({s, millis(), 0, false});
        portENTER_CRITICAL(&g_mux);
        g_sensors = s;
        portEXIT_CRITICAL(&g_mux);
        next += period;
        if (int32_t(micros() - next) > int32_t(period)) // fell behind: skip
          next = micros() + period;
      }
      xTaskNotifyGive(g_publisher_task);
    }

    const int32_t wait = int32_t(next - micros());
    vTaskDelay(wait > 1000 ? pdMS_TO_TICKS(wait / 1000) : 1);
  }
}

// Owns the MADS agent (it is not thread-safe): sends what the sampler queued,
// oldest first, and the system message. Runs above loop()'s priority, so a
// display refresh never holds the queue back. The slow system reads (~25 ms,
// mostly the chip temperature sensor) happen in loop(); this task only
// publishes their latest copy.
void publisher(void *) {
  JsonDocument doc;
  QueuedSample q[MAX_BATCH];
  SensorSample batch[MAX_BATCH];
  SystemSample y;
  uint32_t next_y = micros(), last_rest = millis();
  uint32_t window_start = millis(), sent_in_window = 0, failures = 0;
  uint32_t failed_first = 0;  // the message last counted as a failure
  bool failed_any = false;
  float sent_hz = 0;

  for (;;) {
    // The broker's settings (fetched by begin(), or later if the broker was
    // down then) may rename the topics, and may force the sensors rate: the
    // listed rate nearest 1/period. The saved rate is kept for next time.
    static bool settings_checked = false;
    if (!settings_checked && agent.settings_ok()) {
      settings_checked = true;
      char prefix[38];
      if (agent.setting_string("pub_topic", prefix, sizeof(prefix)) &&
          *prefix) {
        set_topics(prefix);
        g_topics_from_settings = true;
      }
      const int period = agent.setting_int("period", 0); // ms
      if (period > 0) {
        g_sensors_mhz = lroundf(nearest_sensor_rate(1000.0f / period) * 1000);
        g_period_ms = period;
      }
    }

    const uint32_t period_y = 1000000000ULL / g_system_mhz;

    // The oldest queued sample; at 400 Hz up to MAX_BATCH of them in a row
    // (a message never spans a gap in seq, nor a change of rate).
    uint32_t first;
    size_t n = sample_queue.peek(q, MAX_BATCH, first);
    if (n) {
      size_t k = 1;
      while (q[0].batch && k < n && q[k].batch && q[k].seq == q[0].seq + k)
        ++k;
      n = k;
      doc.clear();
      if (q[0].batch) {
        for (size_t i = 0; i < n; ++i)
          batch[i] = q[i].s;
        batch_to_json(batch, n, q[0].seq, FIFO_DT_MS, doc);
      } else {
        sensors_to_json(q[0].s, doc);
      }
      add_user_inputs(doc, false);
      // Stamped with when it was read, not when it is sent.
      if (agent.publish(doc, g_sensors_topic, q[0].ms)) {
        sample_queue.pop(first, n);
        sent_in_window += n;
      } else {
        if (!failed_any || first != failed_first) // once per message, not
          ++failures;                             // per retry
        failed_any = true;
        failed_first = first;
        // A link that is down keeps them for when it is back (a full queue
        // drops the oldest meanwhile); one that is up refused this message
        // (too big?), so drop it rather than hold up the rest.
        if (agent.connected()) {
          sample_queue.pop(first, n);
        } else {
          sample_queue.unpeek();
          vTaskDelay(pdMS_TO_TICKS(10));
        }
      }
    }

    if (int32_t(micros() - next_y) >= 0) {
      portENTER_CRITICAL(&g_mux);
      y = g_system;
      portEXIT_CRITICAL(&g_mux);
      doc.clear();
      system_to_json(y, doc);
      JsonObject pub = doc["pub"].to<JsonObject>();
      pub["sensors_hz"] = g_sensors_mhz / 1000.0f;
      pub["system_hz"] = g_system_mhz / 1000.0f;
      pub["sensors_sent_hz"] = roundf(sent_hz * 10) / 10;
      pub["failures"] = failures;
      pub["broker"] = g_broker;
      pub["port"] = g_broker_port;
      pub["via"] = g_broker_via;
      if (g_period_ms)
        pub["period_ms"] = g_period_ms.load();
      const SampleQueue::Stats st = sample_queue.stats();
      pub["queue"] = g_queue.load();
      pub["queue_peak"] = st.peak;
      pub["dropped"] = st.dropped;
      pub["wifi_sleep"] = g_wifi_sleep.load();
      doc["sys"]["screen"] = g_screen_on.load();
      add_user_inputs(doc, true);
      if (agent.publish(doc, g_system_topic))
        g_blip = true;
      else
        ++failures;
      next_y += period_y;
      if (int32_t(micros() - next_y) > int32_t(period_y))
        next_y = micros() + period_y;
    }

    if (millis() - window_start >= 1000) {
      sent_hz = sent_in_window * 1000.0f / (millis() - window_start);
      window_start = millis();
      sent_in_window = 0;
      const bool up = agent.connected();
      const SampleQueue::Stats st = sample_queue.stats();
      portENTER_CRITICAL(&g_mux);
      g_stats = {sent_hz, failures, up, st.queued, st.peak, st.dropped};
      portEXIT_CRITICAL(&g_mux);
    }

    // An empty queue waits for the sampler, or for the next system message;
    // draining a backlog still leaves loop() a tick every 10 ms.
    if (!n) {
      const int32_t wait = int32_t(next_y - micros());
      ulTaskNotifyTake(pdTRUE, wait > 1000 ? pdMS_TO_TICKS(wait / 1000) : 1);
      last_rest = millis();
    } else if (millis() - last_rest >= 10) {
      vTaskDelay(1);
      last_rest = millis();
    }
  }
}

// A few centred lines on a cleared screen.
void notice(uint16_t color, const char *l1, const char *l2 = nullptr,
            const char *l3 = nullptr) {
  display.fillScreen(TFT_BLACK);
  display.setFont(&fonts::Font2);
  display.setTextDatum(textdatum_t::middle_center);
  display.setTextColor(color);
  const char *lines[3] = {l1, l2, l3};
  for (int i = 0; i < 3; ++i)
    if (lines[i])
      display.drawString(lines[i], 120, 40 + 24 * i);
  display.setTextDatum(textdatum_t::top_left);
}

// The room first, if one is set; then the stored address. Without either the
// agent starts with no broker and the status dot stays red.
void find_broker() {
  const char *room = wifi.setting("room");
  const char *address = wifi.setting("address");
  g_broker_port = atoi(wifi.setting("port"));
  if (*room) {
    notice(TFT_WHITE, "Looking for MADS room", room);
    Mads::BrokerInfo b;
    if (Mads::discover_broker(room, b)) {
      if (!b.encrypted) {
        strlcpy(g_broker_ip, b.ip, sizeof(g_broker_ip));
        g_broker = g_broker_ip;
        g_broker_port = b.settings_port;
        g_broker_via = "room";
        return;
      }
      notice(TFT_ORANGE, "The broker in this room runs", "CURVE, which this sketch", "does not use.");
    } else {
      notice(TFT_ORANGE, "No broker advertising room", room);
    }
    delay(2000);
  }
  if (*address) {
    g_broker = address; // may be a host name: keep the setting's own string
    g_broker_via = "address";
    return;
  }
  notice(TFT_ORANGE, "No MADS broker for this network.",
         "Hold yellow at boot, run nesso-wifi", "and set a room or an address.");
  delay(5000);
}

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0); // don't stall when no terminal is reading USB

  display.begin(); // also makes LED_BUILTIN an output, lit
  digitalWrite(LED_BUILTIN, HIGH); // active low: off until the first blip
  display.setRotation(1);
  touch.begin();
  wifi.set_buttons(CONFIRM_BUTTON, NEXT_BUTTON);
  wifi.set_logo(MADS_LOGO_PNG, sizeof(MADS_LOGO_PNG));
  // All optional; the sketch wants a room or an address (see find_broker).
  wifi.add_setting("room", "MADS discovery room (blank: none)");
  wifi.add_setting("address", "MADS broker address (blank: none)");
  wifi.add_setting("port", "MADS broker settings port", "9092");
  // One for the board, not per network.
  wifi.add_device_setting("name", "MADS agent name and topic root",
                          wifi.device_name());
  wifi.begin(); // returns once connected
  g_agent_name = wifi.setting("name");
  set_topics(g_agent_name);

  const bool imu_ok = telemetry_begin();
  user_inputs.begin();
  Wire.setClock(400000); // every device on the bus supports fast mode
  load_settings();
  WiFi.setSleep(g_wifi_sleep);
  ui.begin();
  SystemSample y;
  read_system(y); // so the first <name>/system publish is not all zeros
  g_system = y;

  find_broker();
  char line[48];
  snprintf(line, sizeof(line), "%s:%u", g_broker, g_broker_port);
  if (*g_broker)
    notice(TFT_WHITE, "Joining MADS broker", line,
           strcmp(g_broker_via, "room") == 0 ? "found by room" : nullptr);
  // Settings fetch can fail if the broker is not up yet; publish() keeps
  // retrying, so carry on either way.
  agent.begin(wifi.ssid(), wifi.password(), g_broker, g_broker_port,
              g_agent_name, g_sensors_topic);
  Serial.printf("Agent %s, WiFi %s, IP %s, broker %s:%u via %s, IMU %s\n",
                g_agent_name, wifi.ssid(), WiFi.localIP().toString().c_str(),
                g_broker, g_broker_port, g_broker_via,
                imu_ok ? "ok" : "FAILED");

  xTaskCreate(publisher, "publisher", 8192, nullptr, 2, &g_publisher_task);
  xTaskCreate(sampler, "sampler", 4096, nullptr, 3, nullptr);
}

void draw_ui() {
  portENTER_CRITICAL(&g_mux);
  const SensorSample s = g_sensors;
  const SystemSample y = g_system;
  const PubStats p = g_stats;
  portEXIT_CRITICAL(&g_mux);
  const MadsInfo m = {g_agent_name, wifi.setting("room"),
                      g_broker,     g_broker_port,
                      g_broker_via, g_topics_from_settings,
                      g_period_ms};
  ui.draw(s, y, p, m, settings());
}

// The screen sleeps after SCREEN_TIMEOUT_MS without a touch or a press; a
// touch or the confirm button wakes it, and that input does nothing else. On
// the sensors and system screens the confirm button toggles it.
void set_screen(bool on) {
  if (on == g_screen_on)
    return;
  I2cGuard bus; // the backlight is on the I2C I/O expander
  if (on) {
    display.wakeup(); // ST7789 out of sleep
    digitalWrite(LCD_BACKLIGHT, HIGH);
  } else {
    digitalWrite(LCD_BACKLIGHT, LOW); // the backlight is most of the draw
    display.sleep();                  // ST7789 sleep mode
  }
  g_screen_on = on;
}

void loop() {
  static bool confirm_was = true;
  bool down;
  NessoGestures::Gesture g;
  bool touching;
  {
    I2cGuard bus; // button (I/O expander) and touch share I2C with the IMU
    down = digitalRead(CONFIRM_BUTTON) == LOW;
    g = gestures.poll();
    touching = gestures.touching();
  }
  bool confirm = down && !confirm_was;
  confirm_was = down;

  static uint32_t last_activity = millis(), last_draw = 0;
  static bool swallow = false; // the touch that woke the screen ends here
  if (touching || confirm)
    last_activity = millis();
  if (swallow) {
    swallow = touching;
    g = NessoGestures::Gesture::none;
  }
  if (!g_screen_on) {
    if (touching || confirm) {
      set_screen(true);
      swallow = touching;
      last_draw = 0; // redraw now, not up to 100 ms later
    }
    g = NessoGestures::Gesture::none;
    confirm = false;
  } else if (confirm && !ui.picking()) {
    set_screen(false);
    confirm = false;
  } else if (millis() - last_activity > SCREEN_TIMEOUT_MS) {
    set_screen(false);
  }

  ui.lock_sensors_rate(g_period_ms != 0);
  Settings set = settings();
  if (ui.handle(g, confirm, set)) {
    if (!g_period_ms)
      g_sensors_mhz = lroundf(set.sensors_hz * 1000);
    g_system_mhz = lroundf(set.system_hz * 1000);
    g_queue = set.queue; // the sampler resizes it
    if (set.wifi_sleep != g_wifi_sleep) {
      g_wifi_sleep = set.wifi_sleep;
      WiFi.setSleep(set.wifi_sleep);
    }
    save_settings();
  }

  // Room picker (swipe up on the MADS screen): list the rooms heard on this
  // network; a new choice is saved for this network and the board restarts
  // into it, so the broker's own pub_topic and period apply from boot.
  if (ui.room_scan_requested()) {
    draw_ui(); // "Looking for MADS rooms..." before the scan blocks the loop
    Mads::BrokerInfo heard[Ui::MAX_ROOMS];
    const size_t n = Mads::list_brokers(heard, Ui::MAX_ROOMS);
    RoomEntry rooms[Ui::MAX_ROOMS];
    for (size_t k = 0; k < n; ++k) {
      strlcpy(rooms[k].room, heard[k].room, sizeof(rooms[k].room));
      strlcpy(rooms[k].ip, heard[k].ip, sizeof(rooms[k].ip));
      rooms[k].encrypted = heard[k].encrypted;
    }
    ui.show_rooms(rooms, n, wifi.setting("room"));
    last_activity = millis(); // the scan is not idle time
  }
  char room[40];
  if (ui.room_chosen(room, sizeof(room))) {
    if (wifi.set_setting("room", room)) {
      notice(TFT_WHITE, "Room set to", room, "restarting...");
      delay(1500);
      ESP.restart();
    }
    notice(TFT_ORANGE, "Could not save room", room);
    delay(2000);
  }

  // Two rising tones when the broker link comes up, two falling when it drops.
  static bool was_connected = false;
  portENTER_CRITICAL(&g_mux);
  const bool connected = g_stats.connected;
  portEXIT_CRITICAL(&g_mux);
  if (connected != was_connected) {
    was_connected = connected;
    const unsigned low = 1047, high = 1568; // C6, G6
    // tone() only queues: the core's tone task plays these in order.
    tone(BEEP_PIN, connected ? low : high, 90);
    tone(BEEP_PIN, 0, 40);
    tone(BEEP_PIN, connected ? high : low, 140);
  }

  // LED blip per system publish. The LED is on the I/O expander, so the
  // publisher task (which must not wait on I2C) only flags it.
  static uint32_t blip_start = 0;
  static bool led_on = false;
  if (g_blip.exchange(false)) {
    I2cGuard bus;
    digitalWrite(LED_BUILTIN, LOW);
    led_on = true;
    blip_start = millis();
  } else if (led_on && millis() - blip_start >= BLIP_MS) {
    I2cGuard bus;
    digitalWrite(LED_BUILTIN, HIGH);
    led_on = false;
  }

  static uint32_t last_system = 0;
  if (millis() - last_system >= 500) {
    last_system = millis();
    SystemSample y;
    read_system(y);
    portENTER_CRITICAL(&g_mux);
    g_system = y;
    portEXIT_CRITICAL(&g_mux);
  }

  if (g_screen_on && (last_draw == 0 || millis() - last_draw >= 100)) {
    last_draw = millis();
    draw_ui();
  }
  delay(15);
}
