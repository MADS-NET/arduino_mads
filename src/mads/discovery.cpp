#include "discovery.hpp"

#include <ArduinoJson.h>
#include <cstring>

#if defined(ARDUINO)
#include "wifi_compat.hpp"
#include <Arduino.h>
#endif

namespace Mads {

bool parse_advertisement(const char *json, size_t len, const char *sender_ip,
                         const char *room, BrokerInfo &out) {
  JsonDocument doc;
  if (deserializeJson(doc, json, len) || !doc.is<JsonObject>())
    return false;
  const char *ip = doc["ip"];
  const char *advertised_room = doc["room"];
  JsonVariantConst settings = doc["ports"]["settings"];
  if (!ip || !advertised_room || !settings.is<int>())
    return false;
  const int port = settings.as<int>();
  if (strcmp(ip, sender_ip) != 0 || port <= 0 || port > 65535 ||
      strlen(ip) >= sizeof(out.ip))
    return false;
  if (room && *room && strcmp(room, advertised_room) != 0)
    return false;

  strcpy(out.ip, ip); // length checked above
  out.settings_port = static_cast<uint16_t>(port);
  out.encrypted = doc["encrypted"] | false;
  const char *version = doc["version"] | "";
  strncpy(out.version, version, sizeof(out.version) - 1);
  out.version[sizeof(out.version) - 1] = '\0';
  strncpy(out.room, advertised_room, sizeof(out.room) - 1);
  out.room[sizeof(out.room) - 1] = '\0';
  return true;
}

#if defined(ARDUINO)
namespace {
// The next waiting advertisement for `room` ("" for any), if there is one.
bool receive(WiFiUDP &udp, const char *room, BrokerInfo &out) {
  const int n = udp.parsePacket();
  if (n <= 0)
    return false;
  char buf[512]; // an advertisement is ~200 bytes
  const int len = udp.read(reinterpret_cast<uint8_t *>(buf), sizeof(buf));
  if (len <= 0 || n > len) // oversized: not an advertisement
    return false;
  char sender[16];
  const IPAddress from = udp.remoteIP();
  snprintf(sender, sizeof(sender), "%u.%u.%u.%u", from[0], from[1], from[2],
           from[3]);
  return parse_advertisement(buf, size_t(len), sender, room, out);
}
} // namespace

bool discover_broker(const char *room, BrokerInfo &out, uint32_t timeout_ms) {
  WiFiUDP udp;
  if (!udp.begin(DISCOVERY_PORT))
    return false;
  bool found = false;
  const uint32_t start = millis();
  while (!found && millis() - start < timeout_ms)
    if (!(found = receive(udp, room, out)))
      delay(20);
  udp.stop();
  return found;
}

size_t list_brokers(BrokerInfo *out, size_t max, uint32_t listen_ms) {
  WiFiUDP udp;
  if (!udp.begin(DISCOVERY_PORT))
    return 0;
  size_t n = 0;
  const uint32_t start = millis();
  while (n < max && millis() - start < listen_ms) {
    if (!receive(udp, "", out[n])) {
      delay(20);
      continue;
    }
    bool seen = false;
    for (size_t k = 0; k < n && !seen; ++k)
      seen = strcmp(out[k].room, out[n].room) == 0;
    if (!seen)
      ++n;
  }
  udp.stop();
  return n;
}
#endif

} // namespace Mads
