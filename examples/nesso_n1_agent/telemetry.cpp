#include "telemetry.h"

// Recursive, so a guarded function can call another one.
static SemaphoreHandle_t i2c_mutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
  return m;
}
I2cGuard::I2cGuard() { xSemaphoreTakeRecursive(i2c_mutex(), portMAX_DELAY); }
I2cGuard::~I2cGuard() { xSemaphoreGiveRecursive(i2c_mutex()); }

#include <WiFi.h>
#include <algorithm>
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
    uint8_t raw[12];
    if (!read_regs(BMI2_ACC_X_LSB_ADDR, raw, sizeof(raw)))
      return false;
    convert(raw, raw + 6, acc, gyr); // registers: accel, then gyro
    return true;
  }

  // The 400 Hz mode streams through the BMI270's FIFO, so samples are spaced
  // by the chip's clock instead of a 1 ms-tick task, and survive a stalled
  // publish (2 KB, ~150 samples at 400 Hz, ~0.4 s) instead of being skipped.

  /// Empties the FIFO and starts buffering accel+gyro frames, with headers so
  /// that overflow shows up as a skip frame.
  void fifo_start() {
    write_reg(BMI2_FIFO_CONFIG_0_ADDR, 0x00); // no sensor time, overwrite oldest
    write_reg(BMI2_FIFO_CONFIG_1_ADDR, 0xD0); // gyr_en | acc_en | header_en
    write_reg(BMI2_CMD_REG_ADDR, BMI2_FIFO_FLUSH_CMD);
    _fifo_len = 0;
  }

  void fifo_stop() { write_reg(BMI2_FIFO_CONFIG_1_ADDR, 0x10); }

  /// Up to `max` buffered samples. `dropped` grows by the frames the FIFO
  /// lost to overflow.
  size_t fifo_read(float (*acc)[3], float (*gyr)[3], size_t max,
                   uint32_t &dropped) {
    uint8_t len_raw[2];
    size_t pending = 0;
    if (read_regs(BMI2_FIFO_LENGTH_0_ADDR, len_raw, 2))
      pending = len_raw[0] | (len_raw[1] & 0x3F) << 8;
    // Top up _fifo with whole frames only. When a read ends inside a frame
    // the BMI270 sends that whole frame again on the next read (measured: a
    // 20-byte read removed 18 bytes from the FIFO), so the cut-off tail is
    // dropped here rather than glued to the resent frame.
    while (pending && _fifo_len < sizeof(_fifo)) {
      const size_t want = std::min({pending, sizeof(_fifo) - _fifo_len,
                                    size_t(I2C_BUFFER_LENGTH)});
      uint8_t *p = _fifo + _fifo_len;
      if (!read_regs(BMI2_FIFO_DATA_ADDR, p, want))
        break;
      size_t keep = 0;
      for (size_t f; keep < want && (f = frame_size(p[keep])) &&
                     keep + f <= want;)
        keep += f;
      if (keep < want && frame_size(p[keep]) == 0) {
        // Lost sync (should not happen): start over, counting what is lost.
        write_reg(BMI2_CMD_REG_ADDR, BMI2_FIFO_FLUSH_CMD);
        dropped += (pending - keep) / 13;
        _fifo_len += keep;
        break;
      }
      if (keep == 0)
        break; // no room for a whole frame yet
      _fifo_len += keep;
      pending -= keep;
    }

    size_t n = 0, i = 0;
    while (i < _fifo_len && n < max) {
      const uint8_t h = _fifo[i] & 0xFC;
      if (h == BMI2_FIFO_HEADER_SKIP_FRM && n > 0)
        break; // a batch never spans a gap, so its samples are evenly spaced
      if (h == BMI2_FIFO_HEADER_GYR_ACC_FRM)
        convert(_fifo + i + 7, _fifo + i + 1, acc[n], gyr[n]), ++n; // gyr, acc
      else if (h == BMI2_FIFO_HEADER_SKIP_FRM)
        dropped += _fifo[i + 1];
      i += frame_size(_fifo[i]); // single-sensor frames (config changes) skipped
    }
    memmove(_fifo, _fifo + i, _fifo_len - i);
    _fifo_len -= i;
    return n;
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
  bool read_regs(uint8_t reg, uint8_t *out, size_t n) {
    I2cGuard bus;
    Wire.beginTransmission(BMI2_I2C_PRIM_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 ||
        Wire.requestFrom(uint8_t(BMI2_I2C_PRIM_ADDR), n) != n)
      return false;
    for (size_t k = 0; k < n; ++k)
      out[k] = Wire.read();
    return true;
  }

  void write_reg(uint8_t reg, uint8_t value) {
    I2cGuard bus;
    Wire.beginTransmission(BMI2_I2C_PRIM_ADDR);
    Wire.write(reg);
    Wire.write(value);
    Wire.endTransmission();
  }

  // Little-endian accel and gyro triplets to g and deg/s, with the Bosch API's
  // gyro cross-axis correction (x depends on z) using the chip's own factor.
  void convert(const uint8_t *a, const uint8_t *g, float acc[3],
               float gyr[3]) const {
    auto s16 = [](const uint8_t *p) { return int16_t(p[0] | p[1] << 8); };
    const int32_t gz = s16(g + 4);
    int32_t gx = s16(g) - (int32_t(_cross_zx) * gz) / 512;
    gx = gx > 32767 ? 32767 : gx < -32768 ? -32768 : gx;
    for (int i = 0; i < 3; ++i)
      acc[i] = s16(a + 2 * i) / 8192.0f; // +-4 g range
    gyr[0] = gx / 16.384f;               // +-2000 dps range
    gyr[1] = s16(g + 2) / 16.384f;
    gyr[2] = gz / 16.384f;
  }

  // Header byte to frame length (header included); 0 for anything else,
  // including 0x80, which is what an empty FIFO returns.
  static size_t frame_size(uint8_t header) {
    switch (header & 0xFC) { // low bits: interrupt tags, masked as Bosch does
    case BMI2_FIFO_HEADER_GYR_ACC_FRM: return 13;
    case BMI2_FIFO_HEADER_ACC_FRM:
    case BMI2_FIFO_HEADER_GYR_FRM: return 7;
    case BMI2_FIFO_HEADER_SKIP_FRM: return 2;
    case BMI2_FIFO_HEADER_SENS_TIME_FRM: return 4;
    case BMI2_FIFO_HEADER_INPUT_CFG_FRM: return 5;
    default: return 0;
    }
  }

  int16_t _cross_zx = 0;
  uint8_t _fifo[256]; // FIFO bytes read but not yet parsed
  size_t _fifo_len = 0;
};

Imu imu;
NessoBattery battery;

constexpr uint8_t ADC_PINS[4] = {D2, D3, GROVE_IO_0, GROVE_IO_1};
constexpr uint8_t BMI270_ADDR = 0x68;
constexpr uint8_t BQ27220_ADDR = NessoBattery::BQ27220_I2C_ADDR;

// One 16-bit little-endian read. The Nesso library reads the two bytes in
// separate transactions, which can tear when the value changes in between.
bool read16(uint8_t addr, uint8_t reg, uint16_t &out) {
  I2cGuard bus;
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
  {
    I2cGuard bus; // charger and expander reads go through Wire too
    s.charge = charge_name(battery.getChargeStatus());
    s.usb = digitalRead(VIN_DETECT) == HIGH;
  }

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

void sensor_fifo(bool on) { on ? imu.fifo_start() : imu.fifo_stop(); }

size_t read_sensor_batch(SensorSample *s, size_t max, uint32_t &dropped) {
  float acc[MAX_BATCH][3], gyr[MAX_BATCH][3];
  const size_t n = imu.fifo_read(acc, gyr, std::min(max, MAX_BATCH), dropped);
  for (size_t k = 0; k < n; ++k) {
    memcpy(s[k].acc, acc[k], sizeof(acc[k]));
    memcpy(s[k].gyr, gyr[k], sizeof(gyr[k]));
  }
  if (n) { // GPIO once per batch, into every sample of it
    SensorSample &last = s[n - 1];
    for (int i = 0; i < 4; ++i)
      last.adc[i] = analogRead(ADC_PINS[i]);
    last.d1 = digitalRead(D1);
    for (size_t k = 0; k + 1 < n; ++k) {
      memcpy(s[k].adc, last.adc, sizeof(last.adc));
      s[k].d1 = last.d1;
    }
  }
  return n;
}

namespace {
void gpio_to_json(const SensorSample &s, JsonDocument &doc) {
  JsonObject gpio = doc["gpio"].to<JsonObject>();
  gpio["d1"] = s.d1;
  gpio["d2"] = s.adc[0];
  gpio["d3"] = s.adc[1];
  gpio["grove0"] = s.adc[2];
  gpio["grove1"] = s.adc[3];
}
} // namespace

void batch_to_json(const SensorSample *s, size_t n, uint32_t seq, float dt_ms,
                   JsonDocument &doc) {
  JsonArray acc = doc["acc"].to<JsonArray>(); // [[x, y, z], ...]
  JsonArray gyr = doc["gyr"].to<JsonArray>();
  for (size_t k = 0; k < n; ++k) {
    JsonArray a = acc.add<JsonArray>(), g = gyr.add<JsonArray>();
    for (int i = 0; i < 3; ++i) {
      a.add(round_to(s[k].acc[i], 0.0001f));
      g.add(round_to(s[k].gyr[i], 0.01f));
    }
  }
  doc["seq"] = seq;
  doc["dt"] = dt_ms;
  gpio_to_json(s[n - 1], doc);
}

void sensors_to_json(const SensorSample &s, JsonDocument &doc) {
  JsonArray acc = doc["acc"].to<JsonArray>(); // [x, y, z]
  JsonArray gyr = doc["gyr"].to<JsonArray>();
  for (int i = 0; i < 3; ++i) {
    acc.add(round_to(s.acc[i], 0.0001f));
    gyr.add(round_to(s.gyr[i], 0.01f));
  }
  gpio_to_json(s, doc);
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
