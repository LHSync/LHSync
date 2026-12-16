#include "tools/fake_headset/fake_headset.h"

#include "core/link/protocol.h"
#include "platform/clock.h"

namespace lhsync {
namespace fakeheadset {

FakeHeadset::~FakeHeadset() { Stop(); }

bool FakeHeadset::Start(const FakeHeadsetConfig &cfg, std::string *error) {
  cfg_ = cfg;
  if (!clock_) clock_ = [](double pc) { return (int64_t)((pc + 1000.0) * 1e9); };
  if (!listener_.Listen(cfg.address, 0, 4, error)) return false;
  tcp_port_ = listener_.port();
  if (!udp_.Open(cfg.address, 0, false, error)) return false;
  udp_port_ = udp_.port();
  run_ = true;
  tcp_thread_ = std::thread([this] { TcpLoop(); });
  udp_thread_ = std::thread([this] { UdpLoop(); });
  return true;
}

void FakeHeadset::Stop() {
  run_ = false;
  if (tcp_thread_.joinable()) tcp_thread_.join();
  if (udp_thread_.joinable()) udp_thread_.join();
  listener_.Close();
  udp_.Close();
}

bool FakeHeadset::Send(const std::string &line) {
  std::lock_guard<std::mutex> g(write_m_);
  if (!client_) return false;
  return client_->WriteAll(line + "\n", 2.0);
}

bool FakeHeadset::Write(platform::TcpStream &s, const std::string &data) {
  std::lock_guard<std::mutex> g(write_m_);
  return s.WriteAll(data, 2.0);
}

void FakeHeadset::UdpLoop() {
  char buf[256];
  while (run_) {
    uint32_t from = 0;
    uint16_t port = 0;
    int n = udp_.RecvFrom(buf, sizeof buf, 0.1, &from, &port);
    if (n <= 0) continue;
    std::string req(buf, (size_t)n);
    if (req.compare(0, 5, kDiscoveryRequest) != 0) continue;
    discovery_requests_++;
    if (!cfg_.answer_discovery) continue;
    DiscoveryReply r;
    r.serial = cfg_.serial;
    r.tcp_port = tcp_port_;
    r.model = cfg_.model;
    r.state = cfg_.state;
    r.part = cfg_.part;
    r.has_peers = cfg_.has_peers;
    r.peers = cfg_.peers;
    udp_.SendTo(from, port, FormatDiscoveryReply(r));
  }
}

void FakeHeadset::TcpLoop() {
  while (run_) {
    platform::TcpStream s;
    if (!listener_.Accept(s, 0.1)) continue;
    Serve(s);
  }
}

void FakeHeadset::Serve(platform::TcpStream &s) {
  double start = platform::MonotonicSeconds();
  connections_++;
  connected_at_ = start;
  drop_ = false;
  {
    std::lock_guard<std::mutex> g(write_m_);
    client_ = &s;
  }
  connected_ = true;
  bool ok = true;
  if (cfg_.hello) {
    LinkHello h;
    h.serial = cfg_.serial;
    h.model = cfg_.model;
    h.fw = cfg_.fw;
    h.module = cfg_.module;
    h.part = cfg_.part;
    h.codename = cfg_.codename;
    h.update = cfg_.update;
    ok = Write(s, FormatHello(h) + "\n");
  }
  if (ok && !cfg_.payload.empty()) {
    CalibrationHeader c;
    c.len = (int64_t)cfg_.payload.size();
    c.name = cfg_.payload_name;
    ok = Write(s, FormatCalibrationHeader(c) + "\n" + cfg_.payload);
  }
  size_t next = 0;
  std::string in;
  char buf[4096];
  while (ok && run_ && !drop_) {
    double now = platform::MonotonicSeconds();
    std::string out;
    while (next < playback_.size() && playback_[next].first <= now - start) {
      out += playback_[next].second;
      out += '\n';
      next++;
    }
    if (!out.empty()) {
      if (!Write(s, out)) break;
      played_ = next;
    }
    double wait = 0.005;
    int n = s.Read(buf, sizeof buf, wait);
    if (n < 0) break;
    if (n == 0) continue;
    in.append(buf, (size_t)n);
    size_t pos;
    while ((pos = in.find('\n')) != std::string::npos) {
      std::string line = in.substr(0, pos);
      in.erase(0, pos + 1);
      if (line == kUpdateRequest) update_requests_++;
      ClockPing p;
      if (ParsePing(line, p)) {
        pings_++;
        ClockPong q;
        q.seq = p.seq;
        q.pc_ns = p.pc_ns;
        q.mono_ns = clock_(platform::MonotonicSeconds());
        if (!Write(s, FormatPong(q) + "\n")) {
          ok = false;
          break;
        }
      }
    }
  }
  {
    std::lock_guard<std::mutex> g(write_m_);
    client_ = nullptr;
  }
  connected_ = false;
  s.Close();
}

}  // namespace fakeheadset
}  // namespace lhsync
