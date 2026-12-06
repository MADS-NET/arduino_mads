// nesso-wifi: provision WiFi credentials onto an Arduino Nesso N1 over BLE.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <cxxopts.hpp>
#include <fmt/core.h>
#include <nlohmann/json.hpp>
#include <rang.hpp>
#include <simpleble/SimpleBLE.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace {

using namespace std::chrono_literals;
using Json = nlohmann::json;

const std::string ServiceUuid = "9b010000-7818-4a97-8c38-952acc340fe8";
const std::string StatusUuid = "9b010001-7818-4a97-8c38-952acc340fe8";
const std::string CommandUuid = "9b010002-7818-4a97-8c38-952acc340fe8";
const std::string NetworksUuid = "9b010003-7818-4a97-8c38-952acc340fe8";
const std::string CredentialsUuid = "9b010004-7818-4a97-8c38-952acc340fe8";
const std::string SavedUuid = "9b010005-7818-4a97-8c38-952acc340fe8";
const std::string SchemaUuid = "9b010006-7818-4a97-8c38-952acc340fe8";
const std::string SettingsUuid = "9b010007-7818-4a97-8c38-952acc340fe8";

std::atomic<bool> Interrupted{false};

void on_sigint(int) { Interrupted = true; }

void install_sigint() {
#ifdef _WIN32
  std::signal(SIGINT, on_sigint);
#else
  // No SA_RESTART, so a blocking read in a prompt returns on Ctrl-C.
  struct sigaction sa{};
  sa.sa_handler = on_sigint;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGINT, &sa, nullptr);
#endif
}

template <typename... Args>
void say(rang::fg color, fmt::format_string<Args...> f, Args &&...args) {
  std::cout << color << fmt::format(f, std::forward<Args>(args)...)
            << rang::fg::reset << std::endl;
}
template <typename... Args>
void fail(fmt::format_string<Args...> f, Args &&...args) {
  std::cerr << rang::fg::red << fmt::format(f, std::forward<Args>(args)...)
            << rang::fg::reset << std::endl;
}

bool starts_with(const std::string &s, const std::string &p) {
  return s.rfind(p, 0) == 0;
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return s;
}

// Prompts; returns nullopt on EOF or Ctrl-C.
std::optional<std::string> read_line(const std::string &prompt) {
  std::cout << prompt << std::flush;
  std::string line;
  if (!std::getline(std::cin, line) || Interrupted)
    return std::nullopt;
  return line;
}

std::optional<std::string> read_password(const std::string &prompt) {
  std::cout << prompt << std::flush;
#ifdef _WIN32
  HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
  DWORD mode = 0;
  bool tty = GetConsoleMode(h, &mode);
  if (tty)
    SetConsoleMode(h, mode & ~ENABLE_ECHO_INPUT);
#else
  termios old{};
  bool tty = tcgetattr(STDIN_FILENO, &old) == 0;
  if (tty) {
    termios noecho = old;
    noecho.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &noecho);
  }
#endif
  std::string line;
  bool ok = static_cast<bool>(std::getline(std::cin, line)) && !Interrupted;
#ifdef _WIN32
  if (tty)
    SetConsoleMode(h, mode);
#else
  if (tty)
    tcsetattr(STDIN_FILENO, TCSANOW, &old);
#endif
  std::cout << std::endl;
  if (!ok)
    return std::nullopt;
  return line;
}

// Latest STATUS value, written by the SimpleBLE thread, awaited by main.
class StatusMonitor {
public:
  void set(std::string v) {
    {
      std::lock_guard lock(_mutex);
      _value = std::move(v);
    }
    _cv.notify_all();
  }
  void clear() { set(""); }

  // Waits until the status starts with one of `prefixes`; nullopt on
  // timeout or Ctrl-C. A lost link is reported as "disconnected".
  std::optional<std::string> wait(const std::vector<std::string> &prefixes,
                                  std::chrono::seconds timeout) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    std::unique_lock lock(_mutex);
    for (;;) {
      for (auto &p : prefixes)
        if (starts_with(_value, p))
          return _value;
      if (Interrupted || std::chrono::steady_clock::now() >= deadline)
        return std::nullopt;
      _cv.wait_for(lock, 100ms);
    }
  }

private:
  std::mutex _mutex;
  std::condition_variable _cv;
  std::string _value;
};

struct Network {
  std::string ssid;
  int rssi;
  int auth; // 0 open, 1 personal, 2 enterprise
};

// A setting declared by the sketch running on the Nesso: per network, or one
// for the whole device (`device`, never required).
struct Setting {
  std::string key, label, fallback;
  bool required = false, device = false;
};
using Settings = std::map<std::string, std::string>;

struct SavedNetwork {
  std::string ssid;
  Settings settings; // only the explicitly stored keys
};

struct Session {
  SimpleBLE::Peripheral dev;
  StatusMonitor status;
  std::chrono::seconds timeout;
  std::vector<Setting> schema; // read once after connecting
  Settings device;             // stored device-wide values, from fetch_saved

  bool has_device_settings() const {
    return std::any_of(schema.begin(), schema.end(),
                       [](auto &d) { return d.device; });
  }

  void write(const std::string &uuid, const std::string &data) {
    dev.write_request(ServiceUuid, uuid, SimpleBLE::ByteArray(data));
  }
  std::string read(const std::string &uuid) {
    return std::string(dev.read(ServiceUuid, uuid));
  }
};

std::string reason_text(const std::string &reason) {
  if (reason == "auth")
    return "wrong password";
  if (reason == "not_found")
    return "network not visible to the Nesso";
  if (reason == "timeout")
    return "timed out connecting to the network";
  if (reason == "busy")
    return "the Nesso is busy, try again";
  if (reason == "not_saved")
    return "that network is not saved on the Nesso";
  if (reason == "bad_request")
    return "the Nesso rejected the request";
  if (reason == "scan")
    return "WiFi scan failed";
  return reason;
}

// Sends credentials; true on success. Never prints the password.
bool send_credentials(Session &s, const std::string &ssid,
                      const std::string &pass, const Settings &settings) {
  Json j = {{"ssid", ssid}, {"pass", pass}};
  if (!settings.empty())
    j["settings"] = settings;
  s.status.clear();
  s.write(CredentialsUuid, j.dump());
  auto r = s.status.wait({"connected:", "failed:", "disconnected"}, s.timeout);
  if (!r) {
    fail("No result from the Nesso within {} s.", s.timeout.count());
  } else if (starts_with(*r, "connected:")) {
    say(rang::fg::green,
        "Connected to {}, IP {}. The Nesso has saved this network.", ssid,
        r->substr(10));
    return true;
  } else if (starts_with(*r, "failed:")) {
    fail("Failed: {}.", reason_text(r->substr(7)));
  } else {
    fail("Lost the BLE connection before a result arrived.");
  }
  return false;
}

// Scans on the device; returns the list, or nullopt if the user gives up.
std::optional<std::vector<Network>> scan_networks(Session &s) {
  for (;;) {
    std::cout << "Scanning WiFi networks..." << std::endl;
    s.status.clear();
    s.write(CommandUuid, "scan");
    auto r = s.status.wait({"scanned:", "failed:", "disconnected"}, 20s);
    if (r && starts_with(*r, "scanned:")) {
      std::vector<Network> nets;
      for (auto &e : Json::parse(s.read(NetworksUuid)))
        nets.push_back({e.at(0), e.at(1), e.at(2)});
      return nets;
    }
    fail("Scan failed: {}", !r ? "timeout"
                            : starts_with(*r, "failed:")
                                ? reason_text(r->substr(7))
                                : *r);
    auto a = read_line("Retry? [Y/n] ");
    if (!a || (!a->empty() && lower(*a)[0] == 'n'))
      return std::nullopt;
  }
}

// Writes a command and waits for `ok_prefix`/failed:. Prints the problem and
// returns nullopt unless the device answered with `ok_prefix`; a "failed:"
// answer is returned (not printed) so callers can special-case it.
std::optional<std::string> run_command(Session &s, const std::string &cmd,
                                       const std::string &ok_prefix) {
  s.status.clear();
  s.write(CommandUuid, cmd);
  auto r = s.status.wait({ok_prefix, "failed:", "disconnected"}, 20s);
  if (!r)
    fail("No answer from the Nesso within 20 s.");
  else if (*r == "disconnected")
    fail("Lost the BLE connection before an answer arrived.");
  else
    return r;
  return std::nullopt;
}

// Fetches the whole saved list, most recent first, page by page.
std::optional<std::vector<SavedNetwork>> fetch_saved(Session &s) {
  std::vector<SavedNetwork> all;
  size_t total = 0;
  do {
    auto r = run_command(
        s, all.empty() ? "saved" : fmt::format("saved:{}", all.size()),
        "saved:");
    if (!r)
      return std::nullopt;
    if (starts_with(*r, "failed:")) {
      fail("Cannot read the saved list: {}.", reason_text(r->substr(7)));
      return std::nullopt;
    }
    auto j = Json::parse(s.read(SavedUuid));
    total = j.at("total");
    if (j.contains("device")) {
      s.device.clear();
      for (auto &[k, v] : j.at("device").items())
        s.device[k] = v.get<std::string>();
    }
    size_t before = all.size();
    for (auto &e : j.at("networks")) {
      SavedNetwork n{e.at("ssid"), {}};
      if (e.contains("settings"))
        for (auto &[k, v] : e.at("settings").items())
          n.settings[k] = v.get<std::string>();
      all.push_back(std::move(n));
    }
    if (all.size() == before) // no progress: avoid looping forever
      break;
  } while (all.size() < total);
  return all;
}

// Reads the declared settings; an empty schema disables every settings prompt.
void read_schema(Session &s) {
  for (auto &e : Json::parse(s.read(SchemaUuid))) {
    auto flag = [&](size_t i) {
      return e.size() > i && e.at(i).is_boolean() && e.at(i).get<bool>();
    };
    s.schema.push_back({e.at(0), e.at(1), e.at(2), flag(3), flag(4)});
  }
}

// The value in effect for a setting, and whether it is the fallback.
std::pair<std::string, bool> effective(const Setting &d,
                                       const Settings &stored) {
  auto it = stored.find(d.key);
  if (it == stored.end())
    return {d.fallback, true};
  return {it->second, false};
}

Settings stored_settings(const std::vector<SavedNetwork> &saved,
                         const std::string &ssid) {
  for (auto &n : saved)
    if (n.ssid == ssid)
      return n.settings;
  return {};
}

// The settings of one scope (per network, or the device's), on one line.
void print_settings(const Session &s, const Settings &stored, bool device) {
  bool first = true;
  for (auto &d : s.schema) {
    if (d.device != device)
      continue;
    auto [v, dflt] = effective(d, stored);
    fmt::print("{}{}={}{}", first ? "   " : "  ", d.key, v,
               dflt ? " (default)" : "");
    first = false;
  }
  fmt::print("\n");
}

void print_saved(const Session &s, const std::vector<SavedNetwork> &saved) {
  if (s.has_device_settings()) {
    fmt::print("Device");
    print_settings(s, s.device, true);
  }
  if (saved.empty())
    std::cout << "No saved networks" << std::endl;
  for (size_t i = 0; i < saved.size(); ++i) {
    fmt::print("{:>3}  {}", i + 1, saved[i].ssid);
    print_settings(s, saved[i].settings, false);
  }
}

// Sends a SETTINGS edit for a saved network, or for the device's own
// settings when `ssid` is empty (no SSID can be); true on success.
bool send_settings(Session &s, const std::string &ssid,
                   const Settings &settings) {
  Json j = {{"settings", settings}};
  if (!ssid.empty())
    j["ssid"] = ssid;
  const std::string what =
      ssid.empty() ? "the device settings" : fmt::format("\"{}\"", ssid);
  s.status.clear();
  s.write(SettingsUuid, j.dump());
  auto r = s.status.wait({"edited:", "failed:", "disconnected"}, 20s);
  if (!r)
    fail("No answer from the Nesso within 20 s.");
  else if (starts_with(*r, "edited:"))
    say(rang::fg::green, "Updated {}", what);
  else if (starts_with(*r, "failed:"))
    fail("Cannot edit {}: {}.", what, reason_text(r->substr(7)));
  else
    fail("Lost the BLE connection before an answer arrived.");
  return r && starts_with(*r, "edited:");
}

// Prints the declared keys with their labels; false if some key of `sets` is
// not declared.
bool check_keys(const Session &s, const Settings &sets) {
  bool ok = true;
  for (auto &[k, v] : sets)
    if (std::none_of(s.schema.begin(), s.schema.end(),
                     [&](auto &d) { return d.key == k; })) {
      fail("Unknown setting '{}'.", k);
      ok = false;
    }
  if (!ok) {
    if (s.schema.empty())
      fail("The Nesso declares no settings.");
    else
      fail("Valid settings:");
    for (auto &d : s.schema)
      fail("  {}  ({})", d.key, d.label);
  }
  return ok;
}

// Forgets one network. Returns 0 on success, 1 if it was not saved, 2 on any
// other failure.
int forget_one(Session &s, const std::string &ssid) {
  auto r = run_command(s, "forget:" + ssid, "forgot:");
  if (!r)
    return 2;
  if (starts_with(*r, "forgot:")) {
    say(rang::fg::green, "Forgot \"{}\" ({} left)", ssid, r->substr(7));
    return 0;
  }
  if (*r == "failed:not_saved") {
    std::cout << "\"" << ssid << "\" is not saved" << std::endl;
    return 1;
  }
  fail("Cannot forget \"{}\": {}.", ssid, reason_text(r->substr(7)));
  return 2;
}

bool forget_all(Session &s) {
  auto r = run_command(s, "forget_all", "forgot:");
  if (r && starts_with(*r, "forgot:")) {
    say(rang::fg::green, "Forgot all saved networks");
    return true;
  }
  if (r)
    fail("Cannot forget all: {}.", reason_text(r->substr(7)));
  return false;
}

// Non-interactive --forget / --forget-all / --saved; returns exit code.
int manage_saved(Session &s, const cxxopts::ParseResult &opt,
                 const Settings &sets) {
  int rc = 0;
  if (opt.count("edit") && !sets.empty()) {
    for (auto &d : s.schema) // an empty value resets to the default
      if (d.required && sets.count(d.key) && sets.at(d.key).empty()) {
        fail("Setting '{}' ({}) is required and cannot be reset.", d.key,
             d.label);
        return 1;
      }
    if (!send_settings(s, opt["edit"].as<std::string>(), sets))
      rc = 1;
  }
  if (opt.count("forget"))
    for (auto &ssid : opt["forget"].as<std::vector<std::string>>())
      if (forget_one(s, ssid) == 2)
        rc = 1;
  if (opt.count("forget-all")) {
    auto saved = fetch_saved(s);
    if (!saved)
      return 1;
    fmt::print("Forgetting {} saved network(s)...\n", saved->size());
    if (!forget_all(s))
      rc = 1;
  }
  if (opt.count("saved")) {
    auto saved = fetch_saved(s);
    if (!saved)
      return 1;
    print_saved(s, *saved);
  }
  return rc;
}

// Prompts for new values of a saved network's settings (or, with an empty
// `ssid`, the device's) and sends the changed ones. Enter keeps the value,
// "-" resets it to the default.
bool edit_settings(Session &s, const std::string &ssid,
                   const Settings &stored) {
  Settings changes;
  for (auto &d : s.schema) {
    if (d.device != ssid.empty())
      continue;
    auto [cur, dflt] = effective(d, stored);
    for (;;) {
      auto a = read_line(fmt::format("{} [{}]: ", d.label, cur));
      if (!a)
        return false;
      if (a->empty() && cur.empty() && d.required) {
        fail("'{}' is required.", d.label);
      } else if (*a == "-" && d.required) {
        fail("'{}' is required and cannot be reset.", d.label);
      } else {
        if (*a == "-" && !dflt)
          changes[d.key] = "";
        else if (!a->empty() && *a != "-" && *a != cur)
          changes[d.key] = *a;
        break;
      }
    }
  }
  if (changes.empty()) {
    std::cout << "No changes" << std::endl;
    return true;
  }
  return send_settings(s, ssid, changes);
}

// Interactive "Saved networks" screen; returns when the user goes back.
void saved_screen(Session &s) {
  while (!Interrupted) {
    auto saved = fetch_saved(s);
    if (!saved)
      return;
    std::cout << "Saved networks" << std::endl;
    print_saved(s, *saved);
    const bool net_settings = std::any_of(
        s.schema.begin(), s.schema.end(), [](auto &d) { return !d.device; });
    auto c = read_line(fmt::format(
        "Number to forget, {}{}[a]ll, [b]ack: ",
        net_settings ? "e<number> to edit, " : "",
        s.has_device_settings() ? "[d]evice settings, " : ""));
    if (!c || c->empty() || lower(*c)[0] == 'b')
      return;
    if (lower(*c)[0] == 'd' && s.has_device_settings()) {
      if (!edit_settings(s, "", s.device) && Interrupted)
        return;
      continue;
    }
    if (lower(*c)[0] == 'e' && net_settings) {
      size_t n = std::strtoul(c->c_str() + 1, nullptr, 10);
      if (n < 1 || n > saved->size())
        fail("Invalid choice.");
      else if (!edit_settings(s, (*saved)[n - 1].ssid,
                              (*saved)[n - 1].settings) &&
               Interrupted)
        return;
      continue;
    }
    if (lower(*c)[0] == 'a') {
      if (saved->empty())
        continue;
      auto y = read_line(
          fmt::format("Forget all {} saved networks? [y/N] ", saved->size()));
      if (y && !y->empty() && lower(*y)[0] == 'y')
        forget_all(s);
      continue;
    }
    size_t n = std::strtoul(c->c_str(), nullptr, 10);
    if (n < 1 || n > saved->size())
      fail("Invalid choice.");
    else
      forget_one(s, (*saved)[n - 1].ssid);
  }
}

void print_networks(const std::vector<Network> &nets) {
  fmt::print("{:>3}  {:<32}  {:<12}  {}\n", "#", "SSID", "Signal", "Security");
  const char *auth_names[] = {"open", "secured", "enterprise"};
  for (size_t i = 0; i < nets.size(); ++i) {
    int r = nets[i].rssi;
    int level = r >= -55 ? 4 : r >= -65 ? 3 : r >= -75 ? 2 : 1;
    std::string bar = std::string(level, '#') + std::string(4 - level, '-');
    fmt::print("{:>3}  {:<32}  {:>4} [{}]  {}\n", i + 1, nets[i].ssid, r, bar,
               auth_names[std::clamp(nets[i].auth, 0, 2)]);
  }
}

// Prompts each per-network setting for `ssid`; Enter keeps the current value
// (stored on the Nesso, else the fallback). Required settings must end up
// non-empty; optional ones may be left empty.
std::optional<Settings> ask_settings(Session &s, const std::string &ssid) {
  Settings out;
  if (s.schema.empty())
    return out;
  auto saved = fetch_saved(s);
  Settings stored = saved ? stored_settings(*saved, ssid) : Settings{};
  for (auto &d : s.schema) {
    if (d.device)
      continue;
    auto cur = effective(d, stored).first;
    for (;;) {
      auto a = read_line(fmt::format("{} [{}]: ", d.label, cur));
      if (!a)
        return std::nullopt;
      std::string v = a->empty() ? cur : *a;
      if (!v.empty() || !d.required) {
        out[d.key] = v;
        break;
      }
      fail("'{}' is required.", d.label);
    }
  }
  return out;
}

// Asks for a password (when needed) and the settings (once), and tries to
// connect until success or the user backs out (empty password).
bool provision(Session &s, const std::string &ssid, bool open) {
  std::optional<Settings> answers;
  auto ask = [&] {
    if (!answers)
      answers = ask_settings(s, ssid);
    return answers.has_value();
  };
  if (open)
    return ask() && send_credentials(s, ssid, "", *answers);
  for (;;) {
    auto p =
        read_password(fmt::format("Password for '{}' (empty = back): ", ssid));
    if (!p || p->empty() || !ask())
      return false;
    if (send_credentials(s, ssid, *p, *answers))
      return true;
    if (Interrupted)
      return false;
  }
}

// Interactive loop; returns exit code.
int interactive(Session &s) {
  while (!Interrupted) {
    auto nets = scan_networks(s);
    if (!nets)
      return 1;
    for (bool list = true; list && !Interrupted;) {
      print_networks(*nets);
      auto c = read_line("Number, [r]escan, [h]idden, [s]aved, [q]uit: ");
      if (!c || c->empty())
        continue;
      char k = lower(*c)[0];
      if (k == 'q')
        return 1;
      if (k == 'r')
        list = false;
      else if (k == 's')
        saved_screen(s);
      else if (k == 'h') {
        auto ssid = read_line("Hidden SSID: ");
        if (!ssid || ssid->empty())
          continue;
        auto o = read_line("Is it an open network? [y/N] ");
        if (!o)
          continue;
        if (provision(s, *ssid, !o->empty() && lower(*o)[0] == 'y'))
          return 0;
      } else {
        size_t n = std::strtoul(c->c_str(), nullptr, 10);
        if (n < 1 || n > nets->size()) {
          fail("Invalid choice.");
        } else if ((*nets)[n - 1].auth == 2) {
          fail("Enterprise networks are not supported by the Nesso.");
        } else if (provision(s, (*nets)[n - 1].ssid,
                             (*nets)[n - 1].auth == 0)) {
          return 0;
        }
      }
    }
  }
  return 1;
}

bool is_nesso(SimpleBLE::Peripheral &p) {
  if (starts_with(p.identifier(), "Nesso-"))
    return true;
  for (auto &svc : p.services())
    if (lower(svc.uuid()) == ServiceUuid)
      return true;
  return false;
}

// --ssid with --set values: every required setting must be given or stored.
int join_ssid(Session &s, const cxxopts::ParseResult &opt,
              const Settings &sets) {
  auto ssid = opt["ssid"].as<std::string>();
  Settings stored;
  if (std::any_of(s.schema.begin(), s.schema.end(),
                  [](auto &d) { return d.required; })) {
    auto saved = fetch_saved(s);
    if (!saved)
      return 1;
    stored = stored_settings(*saved, ssid);
  }
  for (auto &d : s.schema) {
    if (!d.required)
      continue;
    auto it = sets.find(d.key);
    if ((it != sets.end() ? it->second : effective(d, stored).first).empty()) {
      fail("Setting '{}' ({}) is required: add --set {}=...", d.key, d.label,
           d.key);
      return 1;
    }
  }
  return !send_credentials(s, ssid, opt["password"].as<std::string>(), sets);
}

// Device-wide --set values are applied first, in any mode (before a join,
// which closes the link); per-network ones need --ssid or --edit. Then the
// requested mode runs; --set alone ends after the device settings.
int with_settings(Session &s, const cxxopts::ParseResult &opt,
                  const Settings &sets) {
  if (!check_keys(s, sets))
    return 1;
  Settings device, network;
  for (auto &[k, v] : sets)
    (std::find_if(s.schema.begin(), s.schema.end(),
                  [&](auto &d) { return d.key == k; })
             ->device
         ? device
         : network)[k] = v;
  const bool manage = opt.count("forget") || opt.count("forget-all") ||
                      opt.count("saved") || opt.count("edit");
  if (!network.empty() && !opt.count("ssid") && !opt.count("edit")) {
    fail("Setting '{}' is per network: add --ssid or --edit SSID.",
         network.begin()->first);
    return 1;
  }
  if (!device.empty() && !send_settings(s, "", device))
    return 1;
  if (manage)
    return manage_saved(s, opt, network);
  if (opt.count("ssid"))
    return join_ssid(s, opt, network);
  return device.empty() ? interactive(s) : 0;
}

int run(const cxxopts::ParseResult &opt) {
  bool manage = opt.count("forget") || opt.count("forget-all") ||
                opt.count("saved") || opt.count("edit");
  if (manage && opt.count("ssid")) {
    fail("--forget, --forget-all, --saved and --edit cannot be combined with "
         "--ssid.");
    return 1;
  }
  if (opt.count("edit") && (opt.count("forget") || opt.count("forget-all"))) {
    fail("--edit cannot be combined with --forget or --forget-all.");
    return 1;
  }
  if (opt.count("edit") && !opt.count("set")) {
    fail("--edit requires at least one --set KEY=VALUE.");
    return 1;
  }
  Settings sets;
  if (opt.count("set"))
    for (auto &kv : opt["set"].as<std::vector<std::string>>()) {
      auto eq = kv.find('=');
      if (eq == 0 || eq == std::string::npos) {
        fail("Invalid --set '{}': expected KEY=VALUE.", kv);
        return 1;
      }
      sets[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
  if (!SimpleBLE::Adapter::bluetooth_enabled()) {
    fail("Bluetooth is off or unavailable. Turn it on and retry.");
    return 1;
  }
  auto adapters = SimpleBLE::Adapter::get_adapters();
  if (adapters.empty()) {
    fail("No Bluetooth adapter found.");
    return 1;
  }
  auto &adapter = adapters[0];
  int scan_time = opt["scan-time"].as<int>();
  fmt::print("Scanning for Nesso devices ({} s)...\n", scan_time);
  adapter.scan_for(scan_time * 1000);
  std::vector<SimpleBLE::Peripheral> found;
  for (auto &p : adapter.scan_get_results())
    if (is_nesso(p))
      found.push_back(p);

  if (opt.count("list")) {
    for (auto &p : found)
      fmt::print("{}  {}  {} dBm\n", p.identifier(), p.address(), p.rssi());
    return 0;
  }
  if (opt.count("device")) {
    auto name = opt["device"].as<std::string>();
    std::erase_if(found, [&](auto &p) { return p.identifier() != name; });
  }
  if (found.empty()) {
    fail("No Nesso found. The device must be in setup mode (it shows a BLE "
         "screen). On macOS, the terminal app also needs Bluetooth "
         "permission.");
    return 2;
  }
  size_t pick = 0;
  if (found.size() > 1) {
    for (size_t i = 0; i < found.size(); ++i)
      fmt::print("{:>3}  {}  {} dBm\n", i + 1, found[i].identifier(),
                 found[i].rssi());
    for (;;) {
      auto c = read_line("Choose a device: ");
      if (!c)
        return 1;
      size_t n = std::strtoul(c->c_str(), nullptr, 10);
      if (n >= 1 && n <= found.size()) {
        pick = n - 1;
        break;
      }
    }
  }

  Session s{found[pick], {}, std::chrono::seconds(opt["timeout"].as<int>()), {}, {}};
  fmt::print("Connecting to {}...\n", s.dev.identifier());
  s.dev.set_callback_on_disconnected([&s] { s.status.set("disconnected"); });
  s.dev.connect();
  int rc = 1;
  try {
    bool has_service = false;
    for (auto &svc : s.dev.services())
      has_service |= lower(svc.uuid()) == ServiceUuid;
    if (!has_service) {
      fail("The device does not offer the Nesso WiFi provisioning service.");
    } else {
      s.dev.notify(ServiceUuid, StatusUuid, [&s](SimpleBLE::ByteArray v) {
        s.status.set(std::string(v));
      });
      read_schema(s);
      rc = with_settings(s, opt, sets);
    }
  } catch (const std::exception &e) {
    fail("Error: {}", e.what());
  }
  if (Interrupted)
    fail("Interrupted.");
  try { // the Nesso drops the link itself after success; ignore errors here
    if (s.dev.is_connected())
      s.dev.disconnect();
  } catch (...) {
  }
  return rc;
}

} // namespace

int main(int argc, char **argv) {
  cxxopts::Options options("nesso-wifi",
                           "Provision WiFi credentials onto an Arduino Nesso "
                           "N1 over Bluetooth LE");
  // clang-format off
  options.add_options()
    ("device", "Connect to the Nesso with this name (e.g. Nesso-A1B2)", cxxopts::value<std::string>())
    ("ssid", "Network to join (skips the interactive scan)", cxxopts::value<std::string>())
    ("password", "Network password (with --ssid; default: open network)", cxxopts::value<std::string>()->default_value(""))
    ("scan-time", "Seconds of BLE scanning", cxxopts::value<int>()->default_value("5"))
    ("timeout", "Seconds to wait for the connection result", cxxopts::value<int>()->default_value("30"))
    ("set", "Setting declared by the Nesso sketch (repeatable): a device-wide one (e.g. name) on its own or with any option, a per-network one with --ssid or --edit; an empty value resets to the default", cxxopts::value<std::vector<std::string>>(), "KEY=VALUE")
    ("edit", "Edit the settings of a saved network (needs --set)", cxxopts::value<std::string>(), "SSID")
    ("forget", "Forget this saved network (repeatable)", cxxopts::value<std::vector<std::string>>(), "SSID")
    ("forget-all", "Forget every saved network")
    ("saved", "List the networks saved on the Nesso, with their settings, and exit")
    ("list", "List the Nesso devices found and exit")
    ("h,help", "Show this help");
  // clang-format on
  try {
    auto opt = options.parse(argc, argv);
    if (opt.count("help")) {
      std::cout << options.help() << std::endl;
      return 0;
    }
    install_sigint();
    return run(opt);
  } catch (const cxxopts::exceptions::exception &e) {
    fail("{}\n\n{}", e.what(), options.help());
    return 1;
  } catch (const std::exception &e) {
    fail("Error: {}", e.what());
    return 1;
  }
}
