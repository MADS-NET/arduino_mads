// Your own inputs: extra GPIO, QWIIC or Grove sensors, added to the messages
// this sketch publishes. Edit user_inputs.cpp; as shipped, every method does
// nothing and the messages are unchanged.
//
// Each method gets the message being built and adds fields to it; whatever
// it adds is published with the message, and adding nothing adds nothing:
//
//   msg["co2_ppm"] = reading;            // -> {"acc":..., "co2_ppm": 412}
//
// Field names must not clash with the sketch's own: acc, gyr, gpio, seq,
// dt, battery, temp, wifi, sys, pub, and the MADS envelope (agent_id,
// hostname, millis). A message must stay within 1 KB of JSON in all; past
// that, publish() fails and the system message counts it under pub.failures.
//
// The I2C bus is locked for you during sensors() and system(), so QWIIC and
// Grove reads with Wire are safe there (the QWIIC connector is on the same
// bus as the board's own chips).
#pragma once

#include <ArduinoJson.h>

class UserInputs {
public:
  /// Once, in setup(), after the board's sensors and before publishing
  /// starts: set pin modes, start sensors.
  void begin();

  /// With every sensors message: up to 400 Hz, once per batch at 400 Hz.
  /// Keep it fast (well under a millisecond): it delays the message. It runs
  /// when the message is sent, so with the onboard queue on (link screen) a
  /// message from the backlog after a network stall carries readings newer
  /// than its IMU sample.
  void sensors(JsonObject msg);

  /// With every system message (1 Hz by default): the place for slow
  /// sensors, such as an I2C one that needs a conversion time.
  void system(JsonObject msg);
};

extern UserInputs user_inputs;
