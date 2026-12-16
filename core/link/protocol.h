// Link protocol version 1 between headset part and service: parsers and formatters of every line kind.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/link/camera_frame.h"

namespace lhsync {

constexpr int kLinkVersion = 1;
constexpr int kLinkTcpPort = 47280;
constexpr int kLinkUdpPort = 47281;
extern const char kDiscoveryRequest[];  // "QLHS?"
extern const char kLinkProduct[];       // "QuestLHSync", the product token of the hello line
extern const char kUpdateRequest[];     // "R update": the PC asks a part whose hello says update=1 to update itself

enum class LineKind { Unknown, Hello, Calibration, Frame, Ping, Pong, Text, Info, Warning, Error };

// Kind of a session line by its first character and the space after it.
LineKind KindOf(const std::string &line);

// ' ' to '_' (EncodeValue) and back (DecodeValue).
std::string EncodeValue(const std::string &v);
std::string DecodeValue(const std::string &v);

struct DiscoveryReply {
  int version = kLinkVersion;
  std::string serial;
  int tcp_port = kLinkTcpPort;
  std::string model;              // "" when absent
  std::string state;              // "idle", "capturing", or "" when absent
  bool has_peers = false;         // a peers= field is present
  std::vector<std::string> peers; // peers=<ip,ip,...>; "-" gives an empty list
  std::string part;               // part=<version>, "" when absent
};
// false unless the text starts with "QLHS", a version, a serial and a TCP port. A port of 0 reads as 47280.
bool ParseDiscoveryReply(const std::string &text, DiscoveryReply &out);
std::string FormatDiscoveryReply(const DiscoveryReply &r);

struct LinkHello {
  int version = kLinkVersion;
  std::string serial, model, fw, module;  // "" when absent
  std::string part, codename;             // optional additions, "" when absent
  bool update = false;                    // update=1: the part updates itself on kUpdateRequest
};
// false unless the line starts with "H QuestLHSync <version>".
bool ParseHello(const std::string &line, LinkHello &out);
std::string FormatHello(const LinkHello &h);
// Version of the headset part: `part`; without it `module` less its leading 'v' (a QuestLHSync 1.x part sends no part=,
// and its module version is its version).
std::string HelloPartVersion(const LinkHello &h);

struct CalibrationHeader {
  int64_t len = 0;   // bytes, 1 ..< 64 MiB
  std::string name;  // "" when absent
};
bool ParseCalibrationHeader(const std::string &line, CalibrationHeader &out);
std::string FormatCalibrationHeader(const CalibrationHeader &c);

// F line. Spots are read until nblobs are read or one does not parse.
bool ParseFrame(const char *line, CameraFrame &out);
std::string FormatFrame(const CameraFrame &f);

struct ClockPing {
  uint32_t seq = 0;
  int64_t pc_ns = 0;  // ns, PC clock at sending
};
bool ParsePing(const std::string &line, ClockPing &out);
std::string FormatPing(const ClockPing &p);

struct ClockPong {
  uint32_t seq = 0;
  int64_t pc_ns = 0;    // ns, the ping's PC time
  int64_t mono_ns = 0;  // ns, headset CLOCK_MONOTONIC at answering
};
bool ParsePong(const std::string &line, ClockPong &out);
std::string FormatPong(const ClockPong &q);

struct HeadsetMessage {
  LineKind kind = LineKind::Text;  // Text, Info, Warning or Error
  std::string code;  // E lines: a first word of lower-case letters, digits and '_' with at least one '_'; else ""
  std::string text;  // the rest of the line
};
bool ParseMessage(const std::string &line, HeadsetMessage &out);

}  // namespace lhsync
