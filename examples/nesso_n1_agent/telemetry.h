// What the Nesso N1 measures, and how it is turned into JSON.
#pragma once

#include <Arduino_Nesso_N1.h>
#include <ArduinoJson.h>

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

/// IMU at 200 Hz, ADC pins as inputs, charger set up. Call after Wire is up.
bool telemetry_begin();
void read_sensors(SensorSample &s);
void read_system(SystemSample &s);
void sensors_to_json(const SensorSample &s, JsonDocument &doc);
void system_to_json(const SystemSample &s, JsonDocument &doc);
