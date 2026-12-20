#include "hosts/monado/openhouse_receivers.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>

#include "core/util/json.h"
#include "platform/clock.h"

namespace lhsync {
namespace monado {

bool ParseOpenhouseReceivers(const std::string &line, std::map<std::string, std::string> *out) {
  JVal v;
  if (!JParse(line, v)) return false;
  const JVal *type = v.get("type"), *list = v.get("receivers");
  if (!type || type->t != JVal::Str || type->s != "state" || !list || list->t != JVal::Arr) return false;
  out->clear();
  for (int linked = 1; linked >= 0; linked--)
    for (const JVal &r : list->a) {
      const JVal *serial = r.get("serial"), *device = r.get("connected"), *l = r.get("linked");
      if (!serial || serial->t != JVal::Str || !device || device->t != JVal::Str || device->s.empty()) continue;
      if ((l && l->t == JVal::Bool && l->b) == (linked == 1)) out->emplace(device->s, serial->s);
    }
  return true;
}

int DefaultOpenhousePort() {
  const char *e = getenv("LH_TELEMETRY_PORT");
  if (!e || !*e) return 36840;
  int port = atoi(e);
  return port > 0 && port < 65536 ? port : 0;
}

std::string DefaultOpenhousePreinitDir() {
  const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
  if (x && *x) return std::string(x) + "/lh/preinit";
  return h && *h ? std::string(h) + "/.config/lh/preinit" : std::string();
}

OpenhouseReceivers::~OpenhouseReceivers() {
  {
    std::lock_guard<std::mutex> g(m_);
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
}

std::map<std::string, std::string> OpenhouseReceivers::Get() {
  std::lock_guard<std::mutex> g(m_);
  if (port_ > 0 && !stop_ && !thread_.joinable()) thread_ = std::thread([this] { Run(); });
  return last_;
}

void OpenhouseReceivers::Run() {
  std::unique_lock<std::mutex> g(m_);
  while (!stop_) {
    g.unlock();
    std::map<std::string, std::string> now;
    Ask(&now);  // (failed: empty)
    g.lock();
    last_ = std::move(now);
    wake_.wait_for(g, std::chrono::duration<double>(kAskEveryS), [this] { return stop_; });
  }
}

bool OpenhouseReceivers::Ask(std::map<std::string, std::string> *out) {
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return false;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons((uint16_t)port_);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bool ok = false;
  if (connect(fd, (sockaddr *)&a, sizeof a) == 0) {  // (loopback: at once, one way or the other)
    const double until = platform::MonotonicSeconds() + kTimeoutS;
    std::string buf;
    while (!ok && platform::MonotonicSeconds() < until) {
      {
        std::lock_guard<std::mutex> g(m_);
        if (stop_) break;
      }
      pollfd p{fd, POLLIN, 0};
      if (poll(&p, 1, 100) <= 0) continue;
      char part[16384];
      ssize_t n = recv(fd, part, sizeof part, MSG_DONTWAIT);
      if (n <= 0) break;
      buf.append(part, (size_t)n);
      size_t from = 0, nl;
      while (!ok && (nl = buf.find('\n', from)) != std::string::npos) {
        ok = ParseOpenhouseReceivers(buf.substr(from, nl - from), out);
        from = nl + 1;
      }
      buf.erase(0, from);
      if (buf.size() > (4u << 20)) break;  // no line of openhouse's
    }
  }
  close(fd);
  return ok;
}

}  // namespace monado
}  // namespace lhsync
