#include <string>

#include "core/link/protocol.h"
#include "third_party/doctest/doctest.h"

using namespace lhsync;

TEST_CASE("line kinds") {
  CHECK(KindOf("H QuestLHSync 1") == LineKind::Hello);
  CHECK(KindOf("C 10 x") == LineKind::Calibration);
  CHECK(KindOf("F 0 1 2 3 -1") == LineKind::Frame);
  CHECK(KindOf("P 1 2") == LineKind::Ping);
  CHECK(KindOf("Q 1 2 3") == LineKind::Pong);
  CHECK(KindOf("T x") == LineKind::Text);
  CHECK(KindOf("I x") == LineKind::Info);
  CHECK(KindOf("W x") == LineKind::Warning);
  CHECK(KindOf("E x") == LineKind::Error);
  CHECK(KindOf("Z x") == LineKind::Unknown);
  CHECK(KindOf("QLHS 1") == LineKind::Unknown);
  CHECK(KindOf("F") == LineKind::Unknown);
  CHECK(KindOf("") == LineKind::Unknown);
}

TEST_CASE("discovery reply") {
  DiscoveryReply r;
  REQUIRE(ParseDiscoveryReply("QLHS 1 LHR-00000001 47280 Quest_Pro capturing peers=192.168.1.20,192.168.1.21 part=2.0.0",
                              r));
  CHECK(r.version == 1);
  CHECK(r.serial == "LHR-00000001");
  CHECK(r.tcp_port == 47280);
  CHECK(r.model == "Quest Pro");
  CHECK(r.state == "capturing");
  CHECK(r.has_peers);
  REQUIRE(r.peers.size() == 2);
  CHECK(r.peers[1] == "192.168.1.21");
  CHECK(r.part == "2.0.0");
  DiscoveryReply back;
  REQUIRE(ParseDiscoveryReply(FormatDiscoveryReply(r), back));
  CHECK(FormatDiscoveryReply(back) == FormatDiscoveryReply(r));
  CHECK(back.model == r.model);
  CHECK(back.peers == r.peers);

  DiscoveryReply old;
  REQUIRE(ParseDiscoveryReply("QLHS 1 LHR-00000002 0", old));  // reply without model and state
  CHECK(old.tcp_port == 47280);
  CHECK(old.model.empty());
  CHECK(!old.has_peers);

  DiscoveryReply none;
  REQUIRE(ParseDiscoveryReply("QLHS 1 LHR-00000003 47280 Steam_Frame idle peers=-", none));
  CHECK(none.has_peers);
  CHECK(none.peers.empty());

  CHECK(!ParseDiscoveryReply("QLHS?", r));
  CHECK(!ParseDiscoveryReply("QLHS x LHR-00000001 47280", r));
  CHECK(!ParseDiscoveryReply("QLHS 1 LHR-00000001", r));
  CHECK(!ParseDiscoveryReply("HELLO 1 a 2", r));
}

TEST_CASE("hello") {
  LinkHello h;
  REQUIRE(ParseHello("H QuestLHSync 1 serial=LHR-00000001 model=Quest_3 fw=v78_1 module=1.28 unknown=1 codename=eureka",
                     h));
  CHECK(h.version == 1);
  CHECK(h.serial == "LHR-00000001");
  CHECK(h.model == "Quest 3");
  CHECK(h.fw == "v78 1");
  CHECK(h.module == "1.28");
  CHECK(h.codename == "eureka");
  CHECK(h.part.empty());
  CHECK_FALSE(h.update);
  LinkHello back;
  REQUIRE(ParseHello(FormatHello(h), back));
  CHECK(FormatHello(back) == FormatHello(h));
  CHECK(!ParseHello("H Other 1 serial=x", h));
  CHECK(!ParseHello("H QuestLHSync", h));
  CHECK(!ParseHello("H QuestLHSync one", h));
}

TEST_CASE("hello: a part that updates itself") {
  LinkHello h;
  REQUIRE(ParseHello("H QuestLHSync 1 serial=a model=Steam_Frame fw= module=v2.1.0 part=2.1.0 update=1", h));
  CHECK(h.update);
  CHECK(FormatHello(h) == "H QuestLHSync 1 serial=a model=Steam_Frame module=v2.1.0 part=2.1.0 update=1");
  REQUIRE(ParseHello("H QuestLHSync 1 serial=a update=0", h));
  CHECK_FALSE(h.update);
}

TEST_CASE("hello: the part version") {
  LinkHello h;
  REQUIRE(ParseHello("H QuestLHSync 1 serial=a model=Quest_Pro fw=1 module=v2.0.0 part=2.0.0", h));
  CHECK(HelloPartVersion(h) == "2.0.0");
  // A QuestLHSync 1.x part: no part=.
  REQUIRE(ParseHello("H QuestLHSync 1 serial=a model=Quest_Pro fw=1 module=v1.26", h));
  CHECK(HelloPartVersion(h) == "1.26");
  REQUIRE(ParseHello("H QuestLHSync 1 serial=a model=Quest_Pro fw=1 module=1.28", h));
  CHECK(HelloPartVersion(h) == "1.28");
  REQUIRE(ParseHello("H QuestLHSync 1 serial=a", h));
  CHECK(HelloPartVersion(h).empty());
}

TEST_CASE("calibration header") {
  CalibrationHeader c;
  REQUIRE(ParseCalibrationHeader("C 1234 meta/seacliff", c));
  CHECK(c.len == 1234);
  CHECK(c.name == "meta/seacliff");
  CalibrationHeader back;
  REQUIRE(ParseCalibrationHeader(FormatCalibrationHeader(c), back));
  CHECK(back.len == c.len);
  CHECK(back.name == c.name);
  REQUIRE(ParseCalibrationHeader("C 5", c));
  CHECK(c.name.empty());
  CHECK(!ParseCalibrationHeader("C 0 x", c));
  CHECK(!ParseCalibrationHeader("C -3 x", c));
  CHECK(!ParseCalibrationHeader("C 67108864 x", c));
  CHECK(!ParseCalibrationHeader("C abc", c));
}

TEST_CASE("camera frame") {
  CameraFrame f;
  REQUIRE(ParseFrame("F 2 1043 123456789012 412 2 3205 2401 14 255 1002 333 3 180", f));
  CHECK(f.cam == 2);
  CHECK(f.seq == 1043);
  CHECK(f.t_us == 123456789012LL);
  CHECK(f.mean10 == 412);
  CHECK(f.nblobs == 2);
  REQUIRE(f.spots.size() == 2);
  CHECK(f.spots[0].x10 == 3205);
  CHECK(f.spots[1].peak == 180);
  CHECK(FormatFrame(f) == "F 2 1043 123456789012 412 2 3205 2401 14 255 1002 333 3 180");

  REQUIRE(ParseFrame("F 1 7 1000 300 -1", f));  // not a short frame
  CHECK(f.nblobs == -1);
  CHECK(f.spots.empty());

  REQUIRE(ParseFrame("F 1 7 1000 300 3 10 20 5 250 11 21", f));  // the line ends inside the second spot
  CHECK(f.nblobs == 3);
  CHECK(f.spots.size() == 1);

  CHECK(!ParseFrame("F 1 7 1000", f));
  CHECK(!ParseFrame("F x 7 1000 300 0", f));
  CHECK(!ParseFrame("G 1 7 1000 300 0", f));
}

TEST_CASE("clock round trip") {
  ClockPing p;
  REQUIRE(ParsePing("P 17 1234567890123", p));
  CHECK(p.seq == 17);
  CHECK(p.pc_ns == 1234567890123LL);
  CHECK(FormatPing(p) == "P 17 1234567890123");
  ClockPong q;
  REQUIRE(ParsePong("Q 17 1234567890123 98765432100", q));
  CHECK(q.mono_ns == 98765432100LL);
  CHECK(FormatPong(q) == "Q 17 1234567890123 98765432100");
  CHECK(!ParsePing("P 17", p));
  CHECK(!ParsePing("P -1 5", p));
  CHECK(!ParsePong("Q 1 2", q));
  CHECK(!ParsePong("Q 1 2 x", q));
}

TEST_CASE("headset messages") {
  HeadsetMessage m;
  REQUIRE(ParseMessage("E driver_missing the lhsync_frame driver is not registered", m));
  CHECK(m.kind == LineKind::Error);
  CHECK(m.code == "driver_missing");
  CHECK(m.text == "the lhsync_frame driver is not registered");
  REQUIRE(ParseMessage("E camera open failed", m));
  CHECK(m.code.empty());
  CHECK(m.text == "camera open failed");
  REQUIRE(ParseMessage("I capture started", m));
  CHECK(m.kind == LineKind::Info);
  REQUIRE(ParseMessage("W low light", m));
  CHECK(m.kind == LineKind::Warning);
  REQUIRE(ParseMessage("T 12 34", m));
  CHECK(m.kind == LineKind::Text);
  CHECK(!ParseMessage("F 1 2 3 4 5", m));
  CHECK(!ParseMessage("X y", m));
}

TEST_CASE("value encoding") {
  CHECK(EncodeValue("Quest Pro 2") == "Quest_Pro_2");
  CHECK(DecodeValue("Quest_Pro_2") == "Quest Pro 2");
}
