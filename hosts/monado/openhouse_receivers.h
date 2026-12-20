// The receivers openhouse's driver has each device on, from its local telemetry: 127.0.0.1, one JSON object per line.
#pragma once
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace lhsync {
namespace monado {

// Device serial -> receiver serial, of one "state" line. false: another line. A slot whose device answers goes first.
bool ParseOpenhouseReceivers(const std::string &line, std::map<std::string, std::string> *out);

// LH_TELEMETRY_PORT, as openhouse reads it, without it 36840; 0: off.
int DefaultOpenhousePort();
// Its folder of device configs, <serial>.json each: $XDG_CONFIG_HOME/lh/preinit; "" without a home folder.
std::string DefaultOpenhousePreinitDir();

// Asks on its own thread, which starts at the first Get. The driver sends its state 20 times a second to whoever is
// connected, so this takes one and hangs up.
class OpenhouseReceivers {
 public:
  static constexpr double kAskEveryS = 5;
  static constexpr double kTimeoutS = 2;

  explicit OpenhouseReceivers(int port) : port_(port) {}
  ~OpenhouseReceivers();
  OpenhouseReceivers(const OpenhouseReceivers &) = delete;
  OpenhouseReceivers &operator=(const OpenhouseReceivers &) = delete;

  // What the last answer said; empty without openhouse. Never waits.
  std::map<std::string, std::string> Get();

 private:
  void Run();
  bool Ask(std::map<std::string, std::string> *out);

  const int port_;
  std::mutex m_;
  std::condition_variable wake_;
  std::thread thread_;
  bool stop_ = false;
  std::map<std::string, std::string> last_;
};

}  // namespace monado
}  // namespace lhsync
