// Arduino Nesso N1 as a MADS agent.
//
// * WiFi via NessoWiFiManager: the last used of up to 20 saved networks, or
//   setup mode (yellow button within 2 s of boot, or nothing saved yet) to
//   pick a saved one on screen or provision a new one with `nesso-wifi`.
// * The MADS broker address and settings port are stored with each network:
//   `nesso-wifi` asks for them when adding a network, and edits them later
//   (saved-networks menu, or `--edit SSID --set address=...`).
// * Publishes IMU and GPIO readings on `n1_sensors` (default and max 100 Hz)
//   and battery, temperatures, WiFi and system state on `n1_system` (default
//   and max 1 Hz).
// * Display: swipe left/right between the sensors and system screens; swipe
//   up/down to pick that topic's publish rate (saved across reboots).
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
#include "telemetry.h"
#include "ui.h"
#include <MadsUnoAgent.h>
#include <NessoWiFiManager.h>
#include <Preferences.h>
#include <atomic>

const char *AGENT_NAME = "nesso_n1"; // section looked up in mads.ini
const char *SENSORS_TOPIC = "n1_sensors";
const char *SYSTEM_TOPIC = "n1_system";
#define CONFIRM_BUTTON KEY1 // the yellow one
#define NEXT_BUTTON KEY2    // moves the highlight in WiFi setup

NessoDisplay display;
NessoTouch touch;
NessoGestures gestures(touch);
NessoWiFiManager wifi(display, touch);
Ui ui(display);
Mads::Agent agent;

// Publish rates in mHz, written by the UI and read by the publisher task.
std::atomic<uint32_t> g_sensors_mhz{100000}, g_system_mhz{1000};

// Latest samples and stats, handed from the publisher task to the UI.
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
SensorSample g_sensors = {};
SystemSample g_system = {};
PubStats g_stats = {};

void load_rates() {
  Preferences p;
  if (!p.begin("n1agent", true))
    return; // first boot: keep the defaults
  g_sensors_mhz = p.getUInt("sensors", g_sensors_mhz);
  g_system_mhz = p.getUInt("system", g_system_mhz);
  p.end();
}

void save_rates() {
  Preferences p;
  p.begin("n1agent", false);
  p.putUInt("sensors", g_sensors_mhz);
  p.putUInt("system", g_system_mhz);
  p.end();
}

// Owns the MADS agent (it is not thread-safe) and the IMU/GPIO reads. Runs
// above loop()'s priority, so a display refresh never delays a sample. The
// slow system reads (~25 ms, mostly the chip temperature sensor) happen in
// loop() instead; this task only publishes their latest copy.
void publisher(void *) {
  JsonDocument doc;
  SensorSample s;
  SystemSample y;
  uint32_t next_s = micros(), next_y = micros();
  uint32_t window_start = millis(), sent_in_window = 0, failures = 0;
  float sent_hz = 0;

  for (;;) {
    const uint32_t period_s = 1000000000ULL / g_sensors_mhz;
    const uint32_t period_y = 1000000000ULL / g_system_mhz;

    uint32_t now = micros();
    if (int32_t(now - next_s) >= 0) {
      read_sensors(s);
      doc.clear();
      sensors_to_json(s, doc);
      if (agent.publish(doc, SENSORS_TOPIC))
        ++sent_in_window;
      else
        ++failures;
      // Behind by more than a period (a stalled publish): skip, don't burst.
      next_s += period_s;
      if (int32_t(micros() - next_s) > int32_t(period_s))
        next_s = micros() + period_s;
      portENTER_CRITICAL(&g_mux);
      g_sensors = s;
      portEXIT_CRITICAL(&g_mux);
    }

    now = micros();
    if (int32_t(now - next_y) >= 0) {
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
      if (!agent.publish(doc, SYSTEM_TOPIC))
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
      portENTER_CRITICAL(&g_mux);
      g_stats = {sent_hz, failures, up};
      portEXIT_CRITICAL(&g_mux);
    }

    const int32_t wait_s = int32_t(next_s - micros());
    const int32_t wait_y = int32_t(next_y - micros());
    const int32_t wait = wait_s < wait_y ? wait_s : wait_y;
    vTaskDelay(wait > 1000 ? pdMS_TO_TICKS(wait / 1000) : 1);
  }
}

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0); // don't stall when no terminal is reading USB

  display.begin();
  display.setRotation(1);
  touch.begin();
  wifi.set_buttons(CONFIRM_BUTTON, NEXT_BUTTON);
  wifi.set_logo(MADS_LOGO_PNG, sizeof(MADS_LOGO_PNG));
  wifi.add_setting("address", "MADS broker address"); // required: no default
  wifi.add_setting("port", "MADS broker settings port", "9092");
  wifi.begin(); // returns once connected

  const bool imu_ok = telemetry_begin();
  Wire.setClock(400000); // every device on the bus supports fast mode
  load_rates();
  ui.begin();
  SystemSample y;
  read_system(y); // so the first n1_system publish is not all zeros
  g_system = y;

  const char *broker = wifi.setting("address");
  const uint16_t port = atoi(wifi.setting("port"));
  display.fillScreen(TFT_BLACK);
  display.setFont(&fonts::Font2);
  if (*broker) {
    display.drawString("Joining MADS broker", 8, 50);
    display.drawString(broker, 8, 70);
  } else {
    // Possible for a network saved before settings existed, or picked on
    // screen: nesso-wifi has not been asked for an address yet.
    display.setTextColor(TFT_ORANGE);
    display.drawString("No broker address for this network.", 8, 40);
    display.drawString("Hold yellow at boot, then run", 8, 64);
    display.drawString("nesso-wifi and edit the network.", 8, 82);
    delay(5000);
  }
  // Settings fetch can fail if the broker is not up yet; publish() keeps
  // retrying, so carry on either way.
  agent.begin(wifi.ssid(), wifi.password(), broker, port, AGENT_NAME,
              SENSORS_TOPIC);
  Serial.printf("WiFi %s, IP %s, broker %s:%u, IMU %s\n", wifi.ssid(),
                WiFi.localIP().toString().c_str(), broker, port,
                imu_ok ? "ok" : "FAILED");

  xTaskCreate(publisher, "publisher", 8192, nullptr, 2, nullptr);
}

void loop() {
  static bool confirm_was = true;
  const bool down = digitalRead(CONFIRM_BUTTON) == LOW;
  const bool confirm = down && !confirm_was;
  confirm_was = down;

  float sensors_hz = g_sensors_mhz / 1000.0f, system_hz = g_system_mhz / 1000.0f;
  if (ui.handle(gestures.poll(), confirm, sensors_hz, system_hz)) {
    g_sensors_mhz = lroundf(sensors_hz * 1000);
    g_system_mhz = lroundf(system_hz * 1000);
    save_rates();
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

  static uint32_t last_draw = 0;
  if (millis() - last_draw >= 100) {
    last_draw = millis();
    portENTER_CRITICAL(&g_mux);
    const SensorSample s = g_sensors;
    const SystemSample y = g_system;
    const PubStats p = g_stats;
    portEXIT_CRITICAL(&g_mux);
    ui.draw(s, y, p, g_sensors_mhz / 1000.0f, g_system_mhz / 1000.0f);
  }
  delay(15);
}
