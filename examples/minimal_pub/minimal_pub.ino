// Minimal MADS agent: publishes an analog reading once per loop iteration.
// No subscription -- this is the smallest useful shape (setup() fetches
// settings and opens the PUB connection; loop() only publishes).
//
// No need to #include <ArduinoJson.h> here -- MadsUnoAgent.h already pulls
// it in (Agent::publish(JsonDocument&) depends on it directly).
#include <MadsUnoAgent.h>
#include "arduino_secrets.h" // copy from arduino_secrets.h.example, gitignored

const char *WIFI_SSID = SECRET_WIFI_SSID;
const char *WIFI_PASS = SECRET_WIFI_PASS;
const char *BROKER_HOST = SECRET_BROKER_HOST;
#ifdef ARDUINO_ARDUINO_NESSO_N1
const uint8_t SENSOR_PIN = D2; // the Nesso N1 has no A0; GPIO2 is an ADC pin
#else
const uint8_t SENSOR_PIN = A0;
#endif
const uint16_t SETTINGS_PORT = 9092; // mads.ini [broker] settings_address port

Mads::Agent agent;
JsonDocument doc;

void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  // ESP32 USB serial otherwise blocks up to 2 s per print when no host reads it
  Serial.setTxTimeoutMs(0);
#endif
  bool ok = agent.begin(WIFI_SSID, WIFI_PASS, BROKER_HOST, SETTINGS_PORT,
                        "uno_r4", "sensors");
  Serial.println(ok ? "MADS agent ready" : "MADS agent begin() failed");
}

void loop() {
  doc.clear();
  doc["a0"] = analogRead(SENSOR_PIN);

  // agent_id/hostname/millis are added automatically -- see Mads::Agent's class doc.
  bool ok = agent.publish(doc);
  Serial.print(ok ? "published " : "publish FAILED ");
  Serial.println(agent.last_publish_json());

  delay(200);
}
