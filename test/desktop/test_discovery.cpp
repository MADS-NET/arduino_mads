// Pure unit tests for Mads::parse_advertisement -- no network, no board. The
// first fixture is verbatim what `mads broker` v3.0.0 broadcast on UDP 39092.
#include "discovery.hpp"

#include <cstdio>
#include <cstring>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    ++g_checks;                                                              \
    if (!(cond)) {                                                           \
      ++g_failures;                                                          \
      std::fprintf(stderr, "CHECK FAILED: %s (%s:%d)\n", #cond, __FILE__,    \
                    __LINE__);                                               \
    }                                                                        \
  } while (0)

static const char *kReal =
    "{\"encrypted\":false,\"hostname\":\"Fram-V-5.local\",\"ip\":\"192.168.139.3\","
    "\"ports\":{\"backend\":9091,\"frontend\":9090,\"settings\":9092},"
    "\"prefer_loopback_for_local_services\":true,\"room\":\"mads\","
    "\"version\":\"v3.0.0\"}";

static bool parse(const char *json, const char *sender, const char *room,
                  Mads::BrokerInfo &out) {
  return Mads::parse_advertisement(json, std::strlen(json), sender, room, out);
}

int main() {
  Mads::BrokerInfo b = {};

  // The real packet, by room and with any room.
  CHECK(parse(kReal, "192.168.139.3", "mads", b));
  CHECK(std::strcmp(b.ip, "192.168.139.3") == 0);
  CHECK(b.settings_port == 9092);
  CHECK(!b.encrypted);
  CHECK(std::strcmp(b.version, "v3.0.0") == 0);
  CHECK(std::strcmp(b.room, "mads") == 0);
  CHECK(parse(kReal, "192.168.139.3", "", b));
  CHECK(parse(kReal, "192.168.139.3", nullptr, b));

  // Wrong room, or rooms that only share a prefix.
  CHECK(!parse(kReal, "192.168.139.3", "lab", b));
  CHECK(!parse(kReal, "192.168.139.3", "mad", b));
  CHECK(!parse(kReal, "192.168.139.3", "madsx", b));

  // The desktop client's sanity rule: ip must be the sender.
  CHECK(!parse(kReal, "192.168.139.4", "mads", b));

  // Missing or malformed fields.
  CHECK(!parse("{\"ip\":\"1.2.3.4\",\"room\":\"mads\"}", "1.2.3.4", "mads", b));
  CHECK(!parse("{\"ip\":\"1.2.3.4\",\"room\":\"mads\",\"ports\":{\"frontend\":9090}}",
               "1.2.3.4", "mads", b));
  CHECK(!parse("{\"ip\":\"1.2.3.4\",\"room\":\"mads\",\"ports\":{\"settings\":\"9092\"}}",
               "1.2.3.4", "mads", b));
  CHECK(!parse("{\"ip\":\"1.2.3.4\",\"room\":\"mads\",\"ports\":{\"settings\":70000}}",
               "1.2.3.4", "mads", b));
  CHECK(!parse("{\"room\":\"mads\",\"ports\":{\"settings\":9092}}", "1.2.3.4", "mads", b));
  CHECK(!parse("{\"ip\":\"1.2.3.4\",\"ports\":{\"settings\":9092}}", "1.2.3.4", "", b));
  CHECK(!parse("[1,2,3]", "1.2.3.4", "", b));
  CHECK(!parse("not json", "1.2.3.4", "", b));
  CHECK(!parse("", "1.2.3.4", "", b));

  // An encrypted broker is reported as such; optional fields may be absent.
  CHECK(parse("{\"ip\":\"10.0.0.5\",\"room\":\"lab\",\"encrypted\":true,"
              "\"ports\":{\"settings\":9192}}",
              "10.0.0.5", "lab", b));
  CHECK(b.encrypted && b.settings_port == 9192 && b.version[0] == '\0');

  // A room name longer than BrokerInfo::room is matched whole, then cut.
  CHECK(parse("{\"ip\":\"10.0.0.5\",\"ports\":{\"settings\":9092},"
              "\"room\":\"a-room-name-well-over-forty-characters-long\"}",
              "10.0.0.5", "a-room-name-well-over-forty-characters-long", b));
  CHECK(std::strlen(b.room) == sizeof(b.room) - 1);
  CHECK(std::strcmp(b.room, "a-room-name-well-over-forty-characters-") == 0);

  // Truncated datagram: len shorter than the text.
  CHECK(!Mads::parse_advertisement(kReal, 40, "192.168.139.3", "mads", b));

  std::printf("test_discovery: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
