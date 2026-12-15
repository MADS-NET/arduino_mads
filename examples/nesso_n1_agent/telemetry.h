// What the Nesso N1 measures, and how it is turned into JSON.
#pragma once

#include <Arduino_Nesso_N1.h>
#include <ArduinoJson.h>

/// Hold one of these across every Wire exchange (address write, read, and
/// copying the bytes out) when two tasks share the bus. Wire's own lock in
/// esp32 core 3.3.12 is released inside requestFrom() before it returns the
/// shared byte count, and Wire.read() reads a shared buffer afterwards, so a
/// higher-priority task could slip in and the other got its byte count or its
/// bytes: measured as ~6% failed gauge reads, plus silently wrong values.
class I2cGuard {
public:
  I2cGuard();
  ~I2cGuard();
  I2cGuard(const I2cGuard &) = delete;
  I2cGuard &operator=(const I2cGuard &) = delete;
};

struct SensorSample {
  float acc[3]; // g
  float gyr[3]; // deg/s
  uint16_t adc[4]; // raw 12-bit counts on D2, D3, GROVE_IO_0, GROVE_IO_1
  uint8_t d1;      // GPIO7 has no ADC channel on the ESP32-C6: digital level
};

struct SystemSample {
  float voltage;          // V
  float current;          // A, positive while charging
  float avg_current;      // A
  int16_t power_mw;       // average power, negative while discharging
  uint8_t soc;            // state of charge, %
  uint8_t soh;            // state of health, %
  uint16_t remaining_mah; // charge left
  uint16_t full_mah;      // capacity when full
  uint16_t tte_min;       // time to empty; 0xFFFF when not discharging
  uint16_t ttf_min;       // time to full; 0xFFFF when not charging
  uint16_t cycles;
  const char *charge;     // not_charging, pre_charge, charging, full
  bool usb;               // external power present
  float temp_battery;     // C, gauge's battery sensor
  float temp_gauge;       // C, gauge die
  float temp_chip;        // C, ESP32-C6 die
  float temp_imu;         // C, BMI270 die
  int8_t rssi;
  uint8_t channel;
  uint32_t uptime_s;
  uint32_t heap, heap_min;
};

/// IMU at 400 Hz, ADC pins as inputs, charger set up. Call after Wire is up.
bool telemetry_begin();
void read_sensors(SensorSample &s);
void read_system(SystemSample &s);
void sensors_to_json(const SensorSample &s, JsonDocument &doc);

// 400 Hz mode: samples come from the IMU's FIFO, timed by its clock, and go
// out several per message.
constexpr size_t MAX_BATCH = 12;   // keeps the JSON within the 1 KB publish limit
constexpr float FIFO_DT_MS = 2.5f; // the IMU's 400 Hz output rate
void sensor_fifo(bool on);
/// Up to `max` buffered samples into s[]; GPIO is read once, into all of them.
/// `dropped` grows by the samples the FIFO lost to overflow, which all
/// precede s[0]: a batch never spans a gap.
size_t read_sensor_batch(SensorSample *s, size_t max, uint32_t &dropped);
/// {"acc":[[x,y,z],...], "gyr":[...], "seq":first sample's index, "dt":ms,
///  "gpio":{...} of the last sample}
void batch_to_json(const SensorSample *s, size_t n, uint32_t seq, float dt_ms,
                   JsonDocument &doc);
void system_to_json(const SystemSample &s, JsonDocument &doc);
