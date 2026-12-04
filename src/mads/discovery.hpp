#pragma once

// MADS broker discovery: find a broker by room name instead of by address.
//
// A `mads broker` broadcasts, once a second, a JSON advertisement on UDP port
// 39092 to every interface's broadcast address:
//
//   {"ip":"10.0.0.5","room":"mads","ports":{"settings":9092,"frontend":9090,
//    "backend":9091},"encrypted":false,"version":"v3.0.0","hostname":"lab"}
//
// Discovery only listens: there is no query. This matches what the desktop
// Mads::ServiceDiscovery client accepts, including its one sanity rule, that
// the advertised `ip` must be the packet's sender.

#include <cstddef>
#include <cstdint>

namespace Mads {

struct BrokerInfo {
  char ip[16];            // dotted quad
  uint16_t settings_port; // what Agent::begin() takes
  bool encrypted;         // broker runs --crypto: needs set_crypto() keys
  char version[16];       // e.g. "v3.0.0"; empty if not advertised
  char room[40];          // as advertised; longer names are cut to 39 chars
};

constexpr uint16_t DISCOVERY_PORT = 39092;

/// Checks one advertisement. True when it is well formed, its `ip` equals
/// `sender_ip`, it has a `settings` port, and its room is `room` (any room
/// when `room` is empty); `out` is then filled in.
bool parse_advertisement(const char *json, size_t len, const char *sender_ip,
                         const char *room, BrokerInfo &out);

#if defined(ARDUINO)
/// Listens up to `timeout_ms` for a broker advertising `room`. WiFi must be
/// up. Brokers advertise once a second, so allow a few seconds for a lost
/// packet.
bool discover_broker(const char *room, BrokerInfo &out,
                     uint32_t timeout_ms = 3000);

/// Listens for `listen_ms` and fills `out` with one broker per room heard
/// (the first heard), in the order heard. Returns how many, at most `max`.
size_t list_brokers(BrokerInfo *out, size_t max, uint32_t listen_ms = 3000);
#endif

} // namespace Mads
