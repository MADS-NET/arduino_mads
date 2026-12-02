#include "telemetry.h"

#include <WiFi.h>
#include <esp_system.h>

namespace {

// BMI270 at 400 Hz, so the top 200 Hz publish rate never repeats a sample
// (the Nesso library's own IMU object runs at 25 Hz). BoschSensorClass only
// initialises and configures it: its readAcceleration()/readGyroscope() each
// cost ~2.5 ms of I2C traffic, so read() below fetches both in one burst.
class Imu : public BoschSensorClass {
public:
  Imu() : BoschSensorClass(Wire) {}
  bool begin() { return BoschSensorClass::begin(BOSCH_ACCELEROMETER_ONLY); }

  /// Accel (g) and gyro (deg/s) in one 12-byte read of DATA_8..DATA_19.
  bool read(float acc[3], float gyr[3]) {
    Wire.beginTransmission(BMI2_I2C_PRIM_ADDR);
    Wire.write(BMI2_ACC_X_LSB_ADDR);
    if (Wire.endTransmission(false) != 0 ||
        Wire.requestFrom(uint8_t(BMI2_I2C_PRIM_ADDR), uint8_t(12)) != 12)
      return false;
    int16_t raw[6];
    for (int16_t &v : raw) {
      const uint8_t lo = Wire.read();
      v = int16_t(lo | Wire.read() << 8);
    }
    // The Bosch API's gyro cross-axis correction (x depends on z), with the
    // chip's own factor, captured in configure_sensor().
    const int32_t gx = raw[3] - (int32_t(_cross_zx) * raw[5]) / 512;
    raw[3] = int16_t(gx > 32767 ? 32767 : gx < -32768 ? -32768 : gx);
    for (int i = 0; i < 3; ++i) {
      acc[i] = raw[i] / 8192.0f;      // +-4 g range
      gyr[i] = raw[i + 3] / 16.384f;  // +-2000 dps range
    }
    return true;
  }

protected:
  int8_t configure_sensor(struct bmi2_dev *dev) override {
    // Same as the Nesso library's MyBoschSensor, except for the two ODRs.
    _cross_zx = dev->gyr_cross_sens_zx; // read by bmi270_init() just before
    pinMode(LORA_ENABLE, INPUT); // inits the expander, clears its IRQ status
    bmi2_int_pin_config pin = {};
    pin.pin_type = BMI2_INT1;
    pin.int_latch = BMI2_INT_LATCH;
    pin.pin_cfg[0].lvl = BMI2_INT_ACTIVE_LOW;
    pin.pin_cfg[0].od = BMI2_INT_PUSH_PULL;
    pin.pin_cfg[0].output_en = BMI2_INT_OUTPUT_ENABLE;
    pin.pin_cfg[0].input_en = BMI2_INT_INPUT_DISABLE;

    bmi2_sens_config cfg[2] = {};
    cfg[0].type = BMI2_ACCEL;
    cfg[0].cfg.acc.bwp = BMI2_ACC_NORMAL_AVG4;
    cfg[0].cfg.acc.odr = BMI2_ACC_ODR_400HZ;
    cfg[0].cfg.acc.filter_perf = BMI2_PERF_OPT_MODE;
    cfg[0].cfg.acc.range = BMI2_ACC_RANGE_4G;
    cfg[1].type = BMI2_GYRO;
    cfg[1].cfg.gyr.filter_perf = BMI2_PERF_OPT_MODE;
    cfg[1].cfg.gyr.bwp = BMI2_GYR_NORMAL_MODE;
    cfg[1].cfg.gyr.odr = BMI2_GYR_ODR_400HZ;
    cfg[1].cfg.gyr.range = BMI2_GYR_RANGE_2000;
    cfg[1].cfg.gyr.ois_range = BMI2_GYR_OIS_2000;

    const uint8_t sensors[2] = {BMI2_ACCEL, BMI2_GYRO};
    int8_t r = bmi2_set_int_pin_config(&pin, dev);
    if (r == BMI2_OK)
      r = bmi2_map_data_int(BMI2_DRDY_INT, BMI2_INT1, dev);
    if (r == BMI2_OK)
      r = bmi2_set_sensor_config(cfg, 2, dev);
    if (r == BMI2_OK)
      r = bmi2_sensor_enable(sensors, 2, dev);
    return r;
  }

private:
  int16_t _cross_zx = 0;
};

Imu imu;
NessoBattery battery;

constexpr uint8_t ADC_PINS[4] = {D2, D3, GROVE_IO_0, GROVE_IO_1};
constexpr uint8_t BMI270_ADDR = 0x68;
constexpr uint8_t BQ27220_ADDR = NessoBattery::BQ27220_I2C_ADDR;

// One 16-bit little-endian read. The Nesso library reads the two bytes in
// separate transactions, which can tear when the value changes in between.
bool read16(uint8_t addr, uint8_t reg, uint16_t &out) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(addr, uint8_t(2)) != 2)
    return false;
  const uint8_t lo = Wire.read();
  out = lo | uint16_t(Wire.read()) << 8;
  return true;
}

uint16_t gauge(uint8_t reg) {
  uint16_t v = 0;
  read16(BQ27220_ADDR, reg, v);
  return v;
}

float kelvin10_to_c(uint16_t v) { return v / 10.0f - 273.15f; }

float round_to(float v, float step) { return roundf(v / step) * step; }

const char *charge_name(NessoBattery::ChargeStatus s) {
  switch (s) {
  case NessoBattery::PRE_CHARGE: return "pre_charge";
  case NessoBattery::CHARGING: return "charging";
  case NessoBattery::FULL_CHARGE: return "full";
  default: return "not_charging";
  }
}

} // namespace

bool telemetry_begin() {
  battery.begin(); // charger: 256 mA, 4.2 V, watchdog off, charging enabled
  pinMode(VIN_DETECT, INPUT);
  pinMode(D1, INPUT);
  analogReadResolution(12);
  return imu.begin();
}

void read_sensors(SensorSample &s) {
  imu.read(s.acc, s.gyr);
  for (int i = 0; i < 4; ++i)
    s.adc[i] = analogRead(ADC_PINS[i]);
  s.d1 = digitalRead(D1);
}

void read_system(SystemSample &s) {
  s.voltage = gauge(0x08) / 1000.0f;
  s.current = int16_t(gauge(0x0C)) / 1000.0f;
  s.avg_current = int16_t(gauge(0x14)) / 1000.0f;
  s.power_mw = int16_t(gauge(0x24));
  s.remaining_mah = gauge(0x10);
  s.full_mah = gauge(0x12);
  s.tte_min = gauge(0x16);
  s.ttf_min = gauge(0x18);
  s.cycles = gauge(0x2A);
  s.soc = gauge(0x2C);
  s.soh = gauge(0x2E);
  s.temp_battery = kelvin10_to_c(gauge(0x06));
  s.temp_gauge = kelvin10_to_c(gauge(0x28));
  s.charge = charge_name(battery.getChargeStatus());
  s.usb = digitalRead(VIN_DETECT) == HIGH;

  uint16_t raw;
  s.temp_imu = read16(BMI270_ADDR, 0x22, raw) && raw != 0x8000
                   ? 23.0f + int16_t(raw) / 512.0f
                   : NAN;
  s.temp_chip = temperatureRead();

  s.rssi = WiFi.RSSI();
  s.channel = WiFi.channel();
  s.uptime_s = millis() / 1000;
  s.heap = ESP.getFreeHeap();
  s.heap_min = ESP.getMinFreeHeap();
}

void sensors_to_json(const SensorSample &s, JsonDocument &doc) {
  JsonArray acc = doc["acc"].to<JsonArray>(); // [x, y, z]
  JsonArray gyr = doc["gyr"].to<JsonArray>();
  for (int i = 0; i < 3; ++i) {
    acc.add(round_to(s.acc[i], 0.0001f));
    gyr.add(round_to(s.gyr[i], 0.01f));
  }
  JsonObject gpio = doc["gpio"].to<JsonObject>();
  gpio["d1"] = s.d1;
  gpio["d2"] = s.adc[0];
  gpio["d3"] = s.adc[1];
  gpio["grove0"] = s.adc[2];
  gpio["grove1"] = s.adc[3];
}

void system_to_json(const SystemSample &s, JsonDocument &doc) {
  JsonObject b = doc["battery"].to<JsonObject>();
  b["voltage"] = round_to(s.voltage, 0.001f);
  b["current"] = round_to(s.current, 0.001f);
  b["avg_current"] = round_to(s.avg_current, 0.001f);
  b["power_mw"] = s.power_mw;
  b["soc"] = s.soc;
  b["soh"] = s.soh;
  b["remaining_mah"] = s.remaining_mah;
  b["full_mah"] = s.full_mah;
  if (s.tte_min != 0xFFFF)
    b["tte_min"] = s.tte_min;
  else
    b["tte_min"] = nullptr;
  if (s.ttf_min != 0xFFFF)
    b["ttf_min"] = s.ttf_min;
  else
    b["ttf_min"] = nullptr;
  b["cycles"] = s.cycles;
  b["charge"] = s.charge;
  b["usb"] = s.usb;

  JsonObject t = doc["temp"].to<JsonObject>();
  t["battery"] = round_to(s.temp_battery, 0.1f);
  t["gauge"] = round_to(s.temp_gauge, 0.1f);
  t["chip"] = round_to(s.temp_chip, 0.1f);
  if (!isnan(s.temp_imu))
    t["imu"] = round_to(s.temp_imu, 0.1f);

  JsonObject w = doc["wifi"].to<JsonObject>();
  w["ssid"] = WiFi.SSID();
  w["ip"] = WiFi.localIP().toString();
  w["rssi"] = s.rssi;
  w["channel"] = s.channel;

  JsonObject y = doc["sys"].to<JsonObject>();
  y["uptime_s"] = s.uptime_s;
  y["heap"] = s.heap;
  y["heap_min"] = s.heap_min;
  y["cpu_mhz"] = getCpuFrequencyMhz();
  y["reset"] = int(esp_reset_reason());
}
