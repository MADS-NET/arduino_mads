// The smallest use of NessoWiFiManager: get on WiFi, then print the IP.
#include <NessoWiFiManager.h>

NessoDisplay display;
NessoTouch touch;
NessoWiFiManager wifi(display, touch);

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0); // don't stall when no terminal is reading USB

  display.begin();
  display.setRotation(1);
  touch.begin();
  wifi.begin(); // boot window, saved networks or BLE setup; returns connected

  display.fillScreen(TFT_BLACK);
  display.setFont(&fonts::FreeSansBold9pt7b);
  display.drawString(wifi.ssid(), 8, 30);
  display.drawString(WiFi.localIP().toString(), 8, 60);
}

void loop() {
  Serial.printf("%s %s RSSI %d\n", wifi.ssid(),
                WiFi.localIP().toString().c_str(), WiFi.RSSI());
  delay(2000);
}
