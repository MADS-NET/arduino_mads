// Add your own inputs here; see user_inputs.h. The commented lines are
// examples, not defaults.
#include "user_inputs.h"

#include <Arduino.h>
#include <Wire.h>

UserInputs user_inputs;

// The header and Grove pins are all read already, as raw ADC values in
// "gpio" (ADC_PINS in telemetry.cpp, plus D1): take a pin out of there
// before giving it another use here.

void UserInputs::begin() {
  // pinMode(GROVE_IO_1, INPUT_PULLUP);
}

void UserInputs::sensors(JsonObject msg) {
  // A switch on the Grove port, with every sample:
  // msg["switch"] = digitalRead(GROVE_IO_1) == LOW;
  (void)msg;
}

void UserInputs::system(JsonObject msg) {
  // A TMP102 temperature sensor on QWIIC (address 0x48), once a second:
  // Wire.beginTransmission(0x48);
  // Wire.write(0x00); // temperature register
  // if (Wire.endTransmission(false) == 0 && Wire.requestFrom(0x48, 2) == 2) {
  //   const uint8_t msb = Wire.read(), lsb = Wire.read(); // in this order
  //   msg["temp_qwiic"] = (int16_t(msb << 8 | lsb) >> 4) * 0.0625f; // deg C
  // }
  (void)msg;
}
