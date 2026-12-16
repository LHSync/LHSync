#include "core/link/protocol.h"

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lhsync {

const char kDiscoveryRequest[] = "QLHS?";
const char kLinkProduct[] = "QuestLHSync";
const char kUpdateRequest[] = "R update";

namespace {

std::vector<std::string> Tokens(const std::string &s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\r' || s[i] == '\n')) i++;
    size_t j = i;
    while (j < s.size() && s[j] != ' ' && s[j] != '\r' && s[j] != '\n') j++;
    if (j > i) out.push_back(s.substr(i, j - i));
    i = j;
  }
  return out;
}

bool ToInt64(const std::string &s, int64_t &v) {
  if (s.empty()) return false;
  char *end = nullptr;
  errno = 0;
  long long x = strtoll(s.c_str(), &end, 10);
  if (errno || *end) return false;
  v = (int64_t)x;
  return true;
}

bool ToInt(const std::string &s, int &v) {
  int64_t x;
  if (!ToInt64(s, x) || x < -2147483647 - 1 || x > 2147483647) return false;
  v = (int)x;
  return true;
}

bool ToU32(const std::string &s, uint32_t &v) {
  int64_t x;
  if (!ToInt64(s, x) || x < 0 || x > 4294967295LL) return false;
  v = (uint32_t)x;
  return true;
}

// key=value token: true with key and decoded value.
bool KeyValue(const std::string &t, std::string &k, std::string &v) {
  size_t eq = t.find('=');
  if (eq == std::string::npos || eq == 0) return false;
  k = t.substr(0, eq);
  v = DecodeValue(t.substr(eq + 1));
  return true;
}

void AddField(std::string &line, const char *key, const std::string &value) {
  if (value.empty()) return;
  line += ' ';
  line += key;
  line += '=';
  line += EncodeValue(value);
}

bool IsCode(const std::string &w) {
  if (w.empty() || w.find('_') == std::string::npos) return false;
  for (char c : w)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
  return true;
}

}  // namespace

LineKind KindOf(const std::string &line) {
  if (line.size() < 2 || line[1] != ' ') return LineKind::Unknown;
  switch (line[0]) {
    case 'H': return LineKind::Hello;
    case 'C': return LineKind::Calibration;
    case 'F': return LineKind::Frame;
    case 'P': return LineKind::Ping;
    case 'Q': return LineKind::Pong;
    case 'T': return LineKind::Text;
    case 'I': return LineKind::Info;
    case 'W': return LineKind::Warning;
    case 'E': return LineKind::Error;
    default: return LineKind::Unknown;
  }
}

std::string EncodeValue(const std::string &v) {
  std::string out = v;
  for (char &c : out)
    if (c == ' ') c = '_';
  return out;
}

std::string DecodeValue(const std::string &v) {
  std::string out = v;
  for (char &c : out)
    if (c == '_') c = ' ';
  return out;
}

bool ParseDiscoveryReply(const std::string &text, DiscoveryReply &out) {
  std::vector<std::string> t = Tokens(text);
  DiscoveryReply r;
  if (t.size() < 4 || t[0] != "QLHS" || !ToInt(t[1], r.version) || !ToInt(t[3], r.tcp_port)) return false;
  r.serial = t[2];
  if (r.tcp_port == 0) r.tcp_port = kLinkTcpPort;
  size_t i = 4;
  if (i < t.size() && t[i].find('=') == std::string::npos) {
    if (t[i] != "-") r.model = DecodeValue(t[i]);
    i++;
  }
  if (i < t.size() && t[i].find('=') == std::string::npos) r.state = t[i++];
  for (; i < t.size(); i++) {
    std::string k, v;
    if (!KeyValue(t[i], k, v)) continue;
    if (k == "peers") {
      r.has_peers = true;
      r.peers.clear();
      if (v != "-") {
        size_t b = 0;
        while (b <= v.size()) {
          size_t e = v.find(',', b);
          if (e == std::string::npos) e = v.size();
          if (e > b) r.peers.push_back(v.substr(b, e - b));
          b = e + 1;
        }
      }
    } else if (k == "part") {
      r.part = v;
    }
  }
  out = r;
  return true;
}

std::string FormatDiscoveryReply(const DiscoveryReply &r) {
  std::string s = "QLHS " + std::to_string(r.version) + " " + r.serial + " " + std::to_string(r.tcp_port);
  s += " " + EncodeValue(r.model.empty() ? "-" : r.model);
  s += " " + (r.state.empty() ? std::string("idle") : r.state);
  if (r.has_peers) {
    std::string p;
    for (const std::string &a : r.peers) p += (p.empty() ? "" : ",") + a;
    s += " peers=" + (p.empty() ? std::string("-") : p);
  }
  AddField(s, "part", r.part);
  return s;
}

bool ParseHello(const std::string &line, LinkHello &out) {
  std::vector<std::string> t = Tokens(line);
  LinkHello h;
  if (t.size() < 3 || t[0] != "H" || t[1] != kLinkProduct || !ToInt(t[2], h.version)) return false;
  for (size_t i = 3; i < t.size(); i++) {
    std::string k, v;
    if (!KeyValue(t[i], k, v)) continue;
    if (k == "serial") h.serial = v;
    else if (k == "model") h.model = v;
    else if (k == "fw") h.fw = v;
    else if (k == "module") h.module = v;
    else if (k == "part") h.part = v;
    else if (k == "codename") h.codename = v;
    else if (k == "update") h.update = v == "1";
  }
  out = h;
  return true;
}

std::string HelloPartVersion(const LinkHello &h) {
  if (!h.part.empty()) return h.part;
  if (!h.module.empty() && (h.module[0] == 'v' || h.module[0] == 'V')) return h.module.substr(1);
  return h.module;
}

std::string FormatHello(const LinkHello &h) {
  std::string s = std::string("H ") + kLinkProduct + " " + std::to_string(h.version);
  AddField(s, "serial", h.serial);
  AddField(s, "model", h.model);
  AddField(s, "fw", h.fw);
  AddField(s, "module", h.module);
  AddField(s, "part", h.part);
  AddField(s, "codename", h.codename);
  if (h.update) s += " update=1";
  return s;
}

bool ParseCalibrationHeader(const std::string &line, CalibrationHeader &out) {
  std::vector<std::string> t = Tokens(line);
  CalibrationHeader c;
  if (t.size() < 2 || t[0] != "C" || !ToInt64(t[1], c.len) || c.len <= 0 || c.len >= (64 << 20)) return false;
  if (t.size() >= 3) c.name = t[2];
  out = c;
  return true;
}

std::string FormatCalibrationHeader(const CalibrationHeader &c) {
  std::string s = "C " + std::to_string(c.len);
  if (!c.name.empty()) s += " " + c.name;
  return s;
}

bool ParseFrame(const char *line, CameraFrame &out) {
  if (line[0] != 'F' || line[1] != ' ') return false;
  int cam, nb;
  unsigned k;
  long long tus;
  int mean, off = 0;
  if (sscanf(line, "F %d %u %lld %d %d%n", &cam, &k, &tus, &mean, &nb, &off) < 5) return false;
  out.cam = cam;
  out.seq = k;
  out.t_us = (int64_t)tus;
  out.mean10 = mean;
  out.nblobs = nb;
  out.spots.clear();
  const char *s = line + off;
  for (int i = 0; i < nb; i++) {
    int x10, y10, npx, peak, used = 0;
    if (sscanf(s, " %d %d %d %d%n", &x10, &y10, &npx, &peak, &used) < 4) break;
    s += used;
    out.spots.push_back({x10, y10, npx, peak});
  }
  return true;
}

std::string FormatFrame(const CameraFrame &f) {
  char buf[96];
  snprintf(buf, sizeof buf, "F %d %u %lld %d %d", f.cam, f.seq, (long long)f.t_us, f.mean10, f.nblobs);
  std::string s = buf;
  for (const Spot &p : f.spots) {
    snprintf(buf, sizeof buf, " %d %d %d %d", p.x10, p.y10, p.npx, p.peak);
    s += buf;
  }
  return s;
}

bool ParsePing(const std::string &line, ClockPing &out) {
  std::vector<std::string> t = Tokens(line);
  ClockPing p;
  if (t.size() < 3 || t[0] != "P" || !ToU32(t[1], p.seq) || !ToInt64(t[2], p.pc_ns)) return false;
  out = p;
  return true;
}

std::string FormatPing(const ClockPing &p) {
  return "P " + std::to_string(p.seq) + " " + std::to_string((long long)p.pc_ns);
}

bool ParsePong(const std::string &line, ClockPong &out) {
  std::vector<std::string> t = Tokens(line);
  ClockPong q;
  if (t.size() < 4 || t[0] != "Q" || !ToU32(t[1], q.seq) || !ToInt64(t[2], q.pc_ns) || !ToInt64(t[3], q.mono_ns))
    return false;
  out = q;
  return true;
}

std::string FormatPong(const ClockPong &q) {
  return "Q " + std::to_string(q.seq) + " " + std::to_string((long long)q.pc_ns) + " " +
         std::to_string((long long)q.mono_ns);
}

bool ParseMessage(const std::string &line, HeadsetMessage &out) {
  LineKind k = KindOf(line);
  if (k != LineKind::Text && k != LineKind::Info && k != LineKind::Warning && k != LineKind::Error) return false;
  HeadsetMessage m;
  m.kind = k;
  m.text = line.substr(2);
  while (!m.text.empty() && (m.text.back() == '\r' || m.text.back() == '\n')) m.text.pop_back();
  if (k == LineKind::Error) {
    size_t sp = m.text.find(' ');
    std::string first = m.text.substr(0, sp);
    if (IsCode(first)) {
      m.code = first;
      m.text = sp == std::string::npos ? std::string() : m.text.substr(sp + 1);
    }
  }
  out = m;
  return true;
}

}  // namespace lhsync
