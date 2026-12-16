// Headset link: discovery of headset parts, the choice among them, and one TCP session at a time (link protocol 1).
#pragma once
#include <atomic>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/engine/engine.h"
#include "core/link/protocol.h"
#include "core/util/event.h"
#include "service/headset_registry.h"

namespace lhsync {

struct LinkConfig {
  int tcp_port = kLinkTcpPort;  // port of TCP attempts to addresses without one
  int udp_port = kLinkUdpPort;  // discovery port
  std::vector<std::string> targets;  // "addr[:port]"; empty: directed broadcasts of this PC's interfaces and
                                     // 255.255.255.255
  std::string registry_path;         // headsets.json; "" keeps no file
  double reply_window_s = 0.6;
  double connect_timeout_s = 3;
  double quiet_s = 20;         // no camera frame this long, another candidate exists: the next candidate
  double quiet_again_s = 120;  // the same on the headset's next turn
  double silent_s = 10;        // nothing received this long: the session ends
  double fast_every_s = 2;     // search rounds during the first fast_for_s of a search
  double fast_for_s = 60;
  double slow_every_s = 10;    // search rounds after that
  double ping_every_s = 0.25;  // clock round trips
  double stats_every_s = 60;   // T lines to events at most this often
};

enum class LinkState { Idle, Searching, Connecting, Connected };
// "idle", "searching", "connecting", "connected".
const char *LinkStateName(LinkState s);

struct LinkStatus {
  LinkState state = LinkState::Idle;
  bool hello = false;          // the session's headset part sent its hello
  uint64_t sessions = 0;       // sessions with a hello so far
  std::string address;         // endpoint text of the session; "" when none
  std::string serial;          // from the hello; kept in memory only
  std::string id, model, firmware, part, module, codename;
  std::string picked_by;
  std::string error_code, error_text;  // link error: an E line with a code, or a calibration payload not used
  bool can_update = false;     // the session's part updates itself on RequestUpdate (its hello says update=1)
  std::string update;          // the part's last update line: "<text>" of "I update: <text>", or the text of a
                               // "W update failed: ..." line; kept across sessions until a hello with another version
  double connected_at = -1;    // s, service clock
  double last_frame = -1;      // s, service clock, newest F line
  double search_since = -1;    // s, service clock, start of the current search; < 0 while not searching
  std::vector<HeadsetCandidate> candidates;  // of the last search round, in order
};

// One discovery reply: the sender's address and the reply.
struct DiscoveryResult {
  uint32_t from = 0;
  DiscoveryReply reply;
};
struct DiscoveryTarget {
  uint32_t addr = 0;
  uint16_t port = 0;
};
// Sends the discovery request twice to every target and collects the replies within window_s, one per serial, in
// arrival order (discovery.cpp).
std::vector<DiscoveryResult> Discover(const std::vector<DiscoveryTarget> &targets, double window_s);
// The directed broadcast addresses of this PC's interfaces that are up (no loopback, prefix 1..30) and 255.255.255.255.
std::vector<uint32_t> BroadcastAddresses();

class HeadsetLink {
 public:
  // engine and events outlive the link.
  HeadsetLink(LinkConfig config, Engine &engine, EventSink &events);
  ~HeadsetLink();  // Stop()
  HeadsetLink(const HeadsetLink &) = delete;
  HeadsetLink &operator=(const HeadsetLink &) = delete;

  void Start();
  void Stop();

  // true: search and keep a session; false: end the session and stay idle.
  void SetWanted(bool wanted);
  void SetHosts(const std::vector<std::string> &hosts);  // settings.hosts: "addr[:port]" or host names
  void SetStreamer(const std::string &streamer);
  void SetHmdModel(const std::string &model);  // ModelForHmd of the host's HMD strings
  // The headset chosen for the current streamer: an id, or "" / "auto" for automatic.
  void Choose(const std::string &id);
  // Asks the connected part to update itself to the latest release. false: *error holds why it cannot.
  bool RequestUpdate(std::string *error);

  LinkStatus Status() const;
  // Registry facts for the app start rule: any entry; an entry last used with the current streamer.
  void Remembered(bool *any, bool *with_streamer) const;

 private:
  LinkConfig cfg_;
  Engine &engine_;
  EventSink &events_;
  std::thread th_;
  std::atomic<bool> run_{false}, wanted_{false}, drop_{false}, update_wanted_{false};
  mutable std::mutex m_;
  HeadsetRegistry registry_;
  std::vector<std::string> hosts_;
  std::string streamer_, hmd_model_;
  std::set<std::string> quiet_;       // endpoints that gave way
  std::set<std::string> said_fail_;   // endpoints whose failed connect was reported
  std::string update_from_;           // part version at the last RequestUpdate
  LinkStatus st_;

  void Loop();
  void Round();
  bool Session(const HeadsetCandidate &c, size_t others);
  void Emit(const char *code, std::vector<Field> fields);
  void SetState(LinkState s);
  bool Sleep(double s);
};

}  // namespace lhsync
