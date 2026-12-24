#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <filesystem>
#include "core/util/files.h"

#include "hosts/steamvr/steamvr_host.h"
#include "third_party/doctest/doctest.h"
#include "tests/unit/steamvr/fakes.h"

using namespace lhsync;
using namespace lhsync::test;

namespace {

void OriginalPose(void *, uint32_t, const vr::DriverPose_t &, uint32_t) {}
void *g_vtable[4] = {nullptr, (void *)&OriginalPose, nullptr, nullptr};
FakeDriverHost g_host{g_vtable};

// Reference arithmetic of the transform.
namespace ref {
vr::HmdQuaternion_t Mul(const vr::HmdQuaternion_t &a, const vr::HmdQuaternion_t &b) {
  return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
void Rotate(const vr::HmdQuaternion_t &q, const double v[3], double out[3]) {
  double ux = q.x, uy = q.y, uz = q.z;
  double cx = uy * v[2] - uz * v[1], cy = uz * v[0] - ux * v[2], cz = ux * v[1] - uy * v[0];
  double dx = uy * cz - uz * cy, dy = uz * cx - ux * cz, dz = ux * cy - uy * cx;
  out[0] = v[0] + 2 * (q.w * cx + dx);
  out[1] = v[1] + 2 * (q.w * cy + dy);
  out[2] = v[2] + 2 * (q.w * cz + dz);
}
void RawPose(const vr::DriverPose_t &p, double pos[3], vr::HmdQuaternion_t &q) {
  double head[3], loc[3], raw[3];
  Rotate(p.qRotation, p.vecDriverFromHeadTranslation, head);
  for (int i = 0; i < 3; i++) loc[i] = p.vecPosition[i] + head[i];
  Rotate(p.qWorldFromDriverRotation, loc, raw);
  for (int i = 0; i < 3; i++) pos[i] = raw[i] + p.vecWorldFromDriverTranslation[i];
  q = Mul(Mul(p.qWorldFromDriverRotation, p.qRotation), p.qDriverFromHeadRotation);
}
void Prepend(const Quat &xq0, const double xt[3], vr::DriverPose_t &p) {
  vr::HmdQuaternion_t xq{xq0.w, xq0.x, xq0.y, xq0.z};
  double wt[3];
  Rotate(xq, p.vecWorldFromDriverTranslation, wt);
  p.qWorldFromDriverRotation = Mul(xq, p.qWorldFromDriverRotation);
  for (int i = 0; i < 3; i++) p.vecWorldFromDriverTranslation[i] = wt[i] + xt[i];
}
}  // namespace ref

vr::HmdQuaternion_t RandomQuat(std::mt19937_64 &rng) {
  std::normal_distribution<double> n(0, 1);
  double w = n(rng), x = n(rng), y = n(rng), z = n(rng), s = std::sqrt(w * w + x * x + y * y + z * z);
  return {w / s, x / s, y / s, z / s};
}

vr::DriverPose_t RandomPose(std::mt19937_64 &rng) {
  std::uniform_real_distribution<double> u(-5, 5);
  vr::DriverPose_t p = MakePose();
  p.qRotation = RandomQuat(rng);
  p.qWorldFromDriverRotation = RandomQuat(rng);
  p.qDriverFromHeadRotation = RandomQuat(rng);
  for (int i = 0; i < 3; i++) {
    p.vecPosition[i] = u(rng);
    p.vecWorldFromDriverTranslation[i] = u(rng);
    p.vecDriverFromHeadTranslation[i] = u(rng) * 0.1;
  }
  return p;
}

// HMD 0, station 1 (2.0, channel 5), tracker 2, station 3 (1.0), other 4.
struct Rig {
  FakeProps props;
  FakeRuntime runtime;
  FakePoseSink sink;
  RecordingEvents events;
  Devices devices{props};
  SteamVrHost host{devices, runtime, &events};

  Rig(bool pico = false) {
    props.Add(0, "streamer", vr::TrackedDeviceClass_HMD, pico ? "PICO_HMD" : "HMD-00000001", pico ? "PICO 4 Pico" : "Headset");
    props.Add(1, "lighthouse", vr::TrackedDeviceClass_TrackingReference, "LHB-00000001", "Valve SR Imp", "5");
    props.Add(2, "lighthouse", vr::TrackedDeviceClass_GenericTracker, "LHR-00000001", "Tracker");
    props.Add(3, "lighthouse", vr::TrackedDeviceClass_TrackingReference, "LHB-00000002", "HTC V2-XD/XE", "1");
    props.Add(4, "streamer", vr::TrackedDeviceClass_Controller, "CTL-00000001");
    devices.Scan();
    runtime.driver_host = &g_host;
  }
  void Start() {
    std::string error;
    REQUIRE(host.Start(&sink, &error));
  }
};

bool SamePose(const vr::DriverPose_t &a, const vr::DriverPose_t &b) { return std::memcmp(&a, &b, sizeof a) == 0; }

}  // namespace

TEST_CASE("OnPose: HMD pose passed on with now + poseTimeOffset") {
  Rig r;
  r.Start();
  std::mt19937_64 rng(1);
  vr::DriverPose_t p = RandomPose(rng);
  p.poseTimeOffset = 0.012;
  vr::DriverPose_t before = p;
  CHECK_FALSE(r.host.OnPose(0, p));
  CHECK(SamePose(p, before));
  REQUIRE(r.sink.head.size() == 1);
  CHECK(r.sink.head[0].t == doctest::Approx(1000.012).epsilon(1e-12));
  double pos[3];
  vr::HmdQuaternion_t q;
  ref::RawPose(before, pos, q);
  CHECK(std::fabs(r.sink.head[0].p.x - pos[0]) < 1e-12);
  CHECK(std::fabs(r.sink.head[0].p.y - pos[1]) < 1e-12);
  CHECK(std::fabs(r.sink.head[0].p.z - pos[2]) < 1e-12);
  CHECK(std::fabs(r.sink.head[0].q.w - q.w) < 1e-12);
  CHECK(std::fabs(r.sink.head[0].q.z - q.z) < 1e-12);
  CHECK(r.sink.device.empty());

  // An active transform does not move the HMD.
  Transform x;
  x.active = true;
  x.t = V3{1, 2, 3};
  r.host.Apply(x, true);
  vr::DriverPose_t p2 = before;
  CHECK_FALSE(r.host.OnPose(0, p2));
  CHECK(SamePose(p2, before));

  // Invalid HMD pose: not passed on.
  p2.poseIsValid = false;
  r.host.OnPose(0, p2);
  CHECK(r.sink.head.size() == 2);
}

TEST_CASE("OnPose: station pose stored only when valid, connected, Running_OK, finite, unit quaternion") {
  std::mt19937_64 rng(2);
  vr::DriverPose_t good = RandomPose(rng);
  struct Case {
    const char *name;
    void (*spoil)(vr::DriverPose_t &);
    bool stored;
  };
  const Case cases[] = {
      {"good", [](vr::DriverPose_t &) {}, true},
      {"invalid", [](vr::DriverPose_t &p) { p.poseIsValid = false; }, false},
      {"disconnected", [](vr::DriverPose_t &p) { p.deviceIsConnected = false; }, false},
      {"out of range", [](vr::DriverPose_t &p) { p.result = vr::TrackingResult_Running_OutOfRange; }, false},
      {"calibrating", [](vr::DriverPose_t &p) { p.result = vr::TrackingResult_Calibrating_InProgress; }, false},
      {"nan", [](vr::DriverPose_t &p) { p.vecPosition[1] = std::numeric_limits<double>::quiet_NaN(); }, false},
      {"inf", [](vr::DriverPose_t &p) { p.vecWorldFromDriverTranslation[2] = std::numeric_limits<double>::infinity(); },
       false},
      {"not unit", [](vr::DriverPose_t &p) { p.qRotation = {2, 0, 0, 0}; }, false},
      {"zero", [](vr::DriverPose_t &p) { p.qWorldFromDriverRotation = {0, 0, 0, 0}; }, false},
  };
  for (const Case &c : cases) {
    CAPTURE(c.name);
    Rig r;
    r.Start();
    vr::DriverPose_t p = good;
    c.spoil(p);
    vr::DriverPose_t before = p;
    CHECK_FALSE(r.host.OnPose(1, p));  // no transform, station: unchanged
    CHECK(SamePose(p, before));
    StationSnapshot s;
    CHECK(r.host.Stations(s) == c.stored);
    CHECK(r.sink.device.empty());
    if (!c.stored) continue;
    REQUIRE(s.stations.size() == 1);
    CHECK(s.origin == StationOrigin::Runtime);
    CHECK_FALSE(s.held);
    CHECK(s.settled);
    CHECK(s.epoch == 0);
    CHECK(s.room.empty());
    CHECK(s.stations[0].serial == "LHB-00000001");
    CHECK(s.stations[0].channel == 5);
    CHECK(s.stations[0].generation == Generation::V2);
    double pos[3];
    vr::HmdQuaternion_t q;
    ref::RawPose(good, pos, q);
    CHECK(std::fabs(s.stations[0].p.x - pos[0]) < 1e-12);
    CHECK(std::fabs(s.stations[0].p.y - pos[1]) < 1e-12);
    CHECK(std::fabs(s.stations[0].p.z - pos[2]) < 1e-12);
    M3 R = ToM3(Quat{q.w, q.x, q.y, q.z});
    for (int i = 0; i < 3; i++)
      for (int j = 0; j < 3; j++) CHECK(std::fabs(s.stations[0].R.m[i][j] - R.m[i][j]) < 1e-12);
  }
}

TEST_CASE("OnPose: 1.0 station has no channel; raw poses at install are stored") {
  Rig r;
  r.runtime.raw.resize(8);
  vr::TrackedDevicePose_t &t = r.runtime.raw[3];
  t.bPoseIsValid = true;
  t.bDeviceIsConnected = true;
  t.eTrackingResult = vr::TrackingResult_Running_OK;
  // 90 degrees about +y, at (1, 2, 3).
  double m[3][4] = {{0, 0, 1, 1}, {0, 1, 0, 2}, {-1, 0, 0, 3}};
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 4; j++) t.mDeviceToAbsoluteTracking.m[i][j] = (float)m[i][j];
  r.runtime.raw[1] = t;
  r.runtime.raw[1].bPoseIsValid = false;  // not stored
  r.Start();
  StationSnapshot s;
  REQUIRE(r.host.Stations(s));
  REQUIRE(s.stations.size() == 1);
  CHECK(s.stations[0].serial == "LHB-00000002");
  CHECK(s.stations[0].generation == Generation::V1);
  CHECK(s.stations[0].channel == 0);
  CHECK(s.stations[0].p.x == doctest::Approx(1));
  CHECK(s.stations[0].p.z == doctest::Approx(3));
  CHECK(s.stations[0].R.m[0][2] == doctest::Approx(1));
  CHECK(s.stations[0].R.m[2][0] == doctest::Approx(-1));
}

TEST_CASE("OnPose: tracked device pose passed to the sink") {
  Rig r;
  r.Start();
  std::mt19937_64 rng(3);
  vr::DriverPose_t p = RandomPose(rng);
  p.poseTimeOffset = -0.004;
  vr::DriverPose_t before = p;
  CHECK_FALSE(r.host.OnPose(2, p));
  CHECK(SamePose(p, before));
  REQUIRE(r.sink.device.size() == 1);
  CHECK(r.sink.device[0].device == 2);
  CHECK(r.sink.device[0].t == doctest::Approx(999.996).epsilon(1e-12));
  double pos[3];
  vr::HmdQuaternion_t q;
  ref::RawPose(before, pos, q);
  CHECK(std::fabs(r.sink.device[0].p.x - pos[0]) < 1e-12);
  CHECK(std::fabs(r.sink.device[0].q.x - q.x) < 1e-12);
  CHECK(r.sink.head.empty());

  // Not Running_OK or not valid: not passed on.
  p.result = vr::TrackingResult_Running_OutOfRange;
  r.host.OnPose(2, p);
  p = before;
  p.poseIsValid = false;
  r.host.OnPose(2, p);
  CHECK(r.sink.device.size() == 1);

  // Another tracking system: nothing.
  p = before;
  CHECK_FALSE(r.host.OnPose(4, p));
  CHECK(SamePose(p, before));
  CHECK(r.sink.device.size() == 1);
}

TEST_CASE("OnPose: transform prepended when active, as the reference on 10,000 random poses") {
  Rig r;
  r.Start();
  std::mt19937_64 rng(4);
  std::uniform_real_distribution<double> u(-3, 3);
  double worst = 0;
  for (int i = 0; i < 10000; i++) {
    vr::HmdQuaternion_t xq = RandomQuat(rng);
    Transform x;
    x.active = true;
    x.q = Quat{xq.w, xq.x, xq.y, xq.z};
    x.t = V3{u(rng), u(rng), u(rng)};
    double xt[3] = {x.t.x, x.t.y, x.t.z};
    r.host.Apply(x, i % 2 == 0);
    vr::DriverPose_t p = RandomPose(rng);
    vr::DriverPose_t e = p;
    ref::Prepend(x.q, xt, e);
    uint32_t device = i % 2 ? 1 : 2;  // stations are moved as well
    REQUIRE(r.host.OnPose(device, p));
    const double a[7] = {p.qWorldFromDriverRotation.w, p.qWorldFromDriverRotation.x, p.qWorldFromDriverRotation.y,
                         p.qWorldFromDriverRotation.z, p.vecWorldFromDriverTranslation[0],
                         p.vecWorldFromDriverTranslation[1], p.vecWorldFromDriverTranslation[2]};
    const double b[7] = {e.qWorldFromDriverRotation.w, e.qWorldFromDriverRotation.x, e.qWorldFromDriverRotation.y,
                         e.qWorldFromDriverRotation.z, e.vecWorldFromDriverTranslation[0],
                         e.vecWorldFromDriverTranslation[1], e.vecWorldFromDriverTranslation[2]};
    for (int k = 0; k < 7; k++) worst = std::max(worst, std::fabs(a[k] - b[k]));
    // The rest of the pose is untouched.
    CHECK(p.poseIsValid);
    CHECK(p.vecPosition[0] == e.vecPosition[0]);
    CHECK(p.qRotation.w == e.qRotation.w);
  }
  CHECK(worst < 1e-12);
  HostStats st = r.host.Stats();
  CHECK(st.section == "tap");
  double moved = -1;
  for (auto &n : st.numbers)
    if (n.first == "moved") moved = n.second;
  CHECK(moved == 10000);
}

TEST_CASE("OnPose: hidden for the first 20 s when not active and hide_unplaced is set") {
  Rig r;
  r.Start();
  std::mt19937_64 rng(5);
  vr::DriverPose_t good = RandomPose(rng);
  Transform none;

  // hide_unplaced not set: passed on unchanged.
  r.host.Apply(none, false);
  vr::DriverPose_t p = good;
  CHECK_FALSE(r.host.OnPose(2, p));
  CHECK(SamePose(p, good));

  r.host.Apply(none, true);
  p = good;
  CHECK(r.host.OnPose(2, p));
  CHECK_FALSE(p.poseIsValid);
  CHECK(p.result == vr::TrackingResult_Running_OutOfRange);

  // Base stations are never hidden.
  p = good;
  CHECK_FALSE(r.host.OnPose(1, p));
  CHECK(SamePose(p, good));
  CHECK_FALSE(r.host.OnPose(3, p));

  r.runtime.now += 19.9;
  p = good;
  CHECK(r.host.OnPose(2, p));
  CHECK_FALSE(p.poseIsValid);

  r.runtime.now += 0.2;  // 20.1 s after the first hidden pose
  p = good;
  CHECK_FALSE(r.host.OnPose(2, p));
  CHECK(SamePose(p, good));

  // An active transform restarts the window.
  Transform x;
  x.active = true;
  r.host.Apply(x, true);
  r.host.Apply(none, true);
  p = good;
  CHECK(r.host.OnPose(2, p));
  CHECK_FALSE(p.poseIsValid);
}

TEST_CASE("steamvr host: warnings, stats, start and stop") {
  {
    Rig r;
    r.runtime.change_setting = true;
    r.runtime.space_calibrator = true;
    r.host.Init();
    auto w = r.host.Warnings();
    REQUIRE(w.size() == 2);
    CHECK(w[0] == "restart_steamvr");
    CHECK(w[1] == "space_calibrator_loaded");
    REQUIRE(!r.events.lines.empty());
    CHECK(r.events.lines[0] == "steamvr.setting_changed key=steamvr.activateMultipleDrivers value=true");
  }
  {
    Rig r;
    r.host.Init();
    CHECK(r.host.Warnings().empty());
    CHECK_FALSE(r.host.tap_installed());
    HostStats st = r.host.Stats();
    CHECK(st.section == "tap");
    REQUIRE(st.flags.size() == 1);
    CHECK(st.flags[0].first == "installed");
    CHECK_FALSE(st.flags[0].second);
    r.Start();
    CHECK(r.host.tap_installed());
    CHECK(r.host.Stats().flags[0].second);
    CHECK(g_vtable[1] != (void *)&OriginalPose);
    r.host.Stop();
    CHECK_FALSE(r.host.tap_installed());
    CHECK(g_vtable[1] == (void *)&OriginalPose);
  }
  {
    Rig r;
    r.runtime.driver_host = nullptr;
    std::string error;
    CHECK_FALSE(r.host.Start(&r.sink, &error));
    CHECK_FALSE(error.empty());
  }
}

TEST_CASE("PICO right hand solves a delayed rigid mount before visibility, holds, rejects ambiguity and resets") {
  for (const char *serial : {"PICO_RIGHT","PICO_CONTROLLER_RIGHT","PICO_CONTROLLER_LEFT"}) for (int scenario : {0,1,2,3}) {
    Rig r(true);
    r.props.Add(5,"streamer",vr::TrackedDeviceClass_Controller,serial);
    r.props.Add(6,"lighthouse",vr::TrackedDeviceClass_GenericTracker,"LHR-00000004","Tracker");
    r.devices.Scan();
    r.Start();
    const auto dir=std::filesystem::temp_directory_path()/("lhsync-hand-"+std::to_string(std::random_device{}()));
    r.host.SetModeFile((dir/"mode").string());
    r.host.SetProbe((dir/"probe").string());
    StationSnapshot s;
    s.origin=StationOrigin::OpenHouse;
    s.room="room";
    s.held=true;
    for (int i=0;i<3;++i) s.stations.push_back({"b"+std::to_string(i),{double(i),2.,0.},M3{},0,Generation::V1});
    r.host.Complete(s);
    r.host.Apply({},true);
    Transform x;
    const M3 R=Ry(2.27)*FromRotVec({.048,0.,-.032});
    const V3 t{1.,.04,-.6}, mount{.07,.15,.025};
    auto position=[](double u){return V3{.42*std::sin(1.7*u),1.1+.36*std::cos(u),.3*std::cos(2*u)};};
    auto rot=[](double u){return FromRotVec({.6*std::cos(u*2.7),.7*std::sin(1.5*u),.3*std::sin(2.2*u)});};
    auto pose=[](V3 p,M3 m) {
      auto v=MakePose();
      auto q=ToQuat(m);
      v.qRotation={q.w,q.x,q.y,q.z};
      for (int i=0;i<3;++i) v.vecPosition[i]=p[i];
      return v;
    };
    for (int i=0;i<=1200;++i) {
      double u=i*.01;
      r.runtime.now=1000+u;
      if (i%5==0) {
        r.host.Complete(s);
        x=r.host.RefineRoom({},true,false);
        r.host.Apply(x,true);
      }
      if (scenario==2) u=0;
      auto a=pose(position(u),rot(u));
      REQUIRE_FALSE(r.host.OnPose(5,a));
      u-=.03;
      V3 noise={.004*std::sin(43*u),.004*std::cos(71*u),.004*std::sin(58*u)};
      auto b=pose(T(R)*(position(u)+rot(u)*mount-t+noise),T(R)*rot(u)*Ry(-1.3));
      auto c=scenario==1?b:MakePose();
      r.host.OnPose(2,c);
      if (scenario!=3 && i%130>10) r.host.OnPose(6,b);
    }
    if (scenario!=0 || std::string(serial)=="PICO_CONTROLLER_LEFT") { CHECK_FALSE(x.active); continue; }
    REQUIRE(x.active);
    CHECK(QuatDeg(x.q,ToQuat(R))<.4);
    CHECK(norm(x.t-t)<.012);
    auto tracker=MakePose();
    tracker.vecVelocity[0]=1.;
    REQUIRE(r.host.OnPose(6,tracker));
    CHECK(tracker.vecPosition[0]==doctest::Approx(.03));
    auto lost=s;
    lost.stations.pop_back();
    r.host.Complete(lost);
    CHECK(r.host.RefineRoom({},true,false).active);
    r.host.Complete(s);
    r.runtime.now+=20;
    CHECK(r.host.RefineRoom({},true,false).active);
    s.room="new";
    r.host.Complete(s);
    CHECK_FALSE(r.host.RefineRoom({},true,false).active);
  }
}

TEST_CASE("PICO automatic mode applies the same transform to trackers and stations, independent of stored offsets") {
  Rig r(true);
  const auto dir=std::filesystem::temp_directory_path()/("lhsync-auto-"+std::to_string(std::random_device{}()));
  REQUIRE(std::filesystem::create_directory(dir));
  auto mode=(dir/"pico-room.mode").string();
  r.host.SetModeFile(mode);
  r.host.SetProbe((dir/"probe").string());
  r.host.SetPicoHeightProfile(true);
  r.host.AddRoom("PICO2 2 1 LHB-00000001 LHB-00000002 LHR-00000001 0 0 0  0 0 0  0 0 0  0 0 0  .035 0 0  0 0 0  1 0 0",1);
  r.Start();
  for (int id:{1,3}) {
    auto base=MakePose();
    base.vecPosition[0]=(id-1)/2;
    r.host.OnPose(id,base);
  }
  Transform x{true,ToQuat(Ry(.7)),{1,.2,-.3}};
  r.host.Apply(x,true);
  CHECK(r.host.AutomaticRoom());
  for (int id:{1,2}) {
    auto p=MakePose();
    p.vecVelocity[0]=1.7;
    REQUIRE(r.host.OnPose(id,p));
    CHECK(p.vecPosition[0]==0);
    CHECK(p.vecWorldFromDriverTranslation[0]==doctest::Approx(1.));
    CHECK(p.vecWorldFromDriverTranslation[1]==doctest::Approx(.2));
    CHECK(p.qWorldFromDriverRotation.y==doctest::Approx(x.q.y));
  }
  r.host.Apply(Transform{},true);
  auto t=MakePose();
  r.host.OnPose(2,t);
  r.runtime.now+=25;
  t=MakePose();
  r.host.OnPose(2,t);
  CHECK_FALSE(t.poseIsValid);
  REQUIRE(WriteFileAtomic(mode,"manual"));
  r.host.Apply(x,true);
  CHECK_FALSE(r.host.AutomaticRoom());
  t=MakePose();
  r.host.OnPose(2,t);
  CHECK(t.vecWorldFromDriverTranslation[0]==doctest::Approx(1.+.035*std::cos(.7)));
  REQUIRE(WriteFileAtomic(mode,"auto"));
  r.runtime.now+=1;
  r.host.Apply(x,true);
  CHECK(r.host.AutomaticRoom());
  t=MakePose();
  r.host.OnPose(2,t);
  CHECK(t.vecWorldFromDriverTranslation[0]==doctest::Approx(1.));
  std::filesystem::remove(mode);
  std::filesystem::remove(dir);
}

TEST_CASE("PICO 4: cap tracker motion prediction and leave stationary output unchanged") {
  Rig r(true);
  r.Start();
  Transform x;
  x.active = true;
  r.host.Apply(x, false);
  for (double speed : {0.0, 1.0, 5.0}) {
    auto p = MakePose();
    p.vecVelocity[0] = speed;
    double initial = p.vecPosition[0];
    REQUIRE(r.host.OnPose(2, p));
    CHECK(p.vecPosition[0] == doctest::Approx(initial + std::min(0.08, 0.03 * speed)));
    auto station = MakePose();
    station.vecVelocity[0] = speed;
    REQUIRE(r.host.OnPose(1, station));
    CHECK(station.vecPosition[0] == initial);
  }
}

TEST_CASE("PICO height profile follows transformed height and leaves stations alone") {
  Rig r(true);
  r.host.SetPicoHeightProfile(true);
  r.Start();
  Transform x;
  x.active = true;
  x.t.y = 1.0;
  r.host.Apply(x, false);
  for (auto sample : {std::pair<double,double>{0.2,0.014}, {0.79,0.0095}, {1.0,0.005}, {1.8,0.009}}) {
    auto p = MakePose();
    p.vecPosition[1] = sample.first - 1.0;
    REQUIRE(r.host.OnPose(2, p));
    CHECK(p.vecWorldFromDriverTranslation[1] == doctest::Approx(1.0 + sample.second));
    auto station = MakePose();
    REQUIRE(r.host.OnPose(1, station));
    CHECK(station.vecWorldFromDriverTranslation[1] == doctest::Approx(1.0));
  }
}

TEST_CASE("PICO room profile replaces height fallback only for matching raw stations") {
  Rig r(true);
  r.props.Add(5, "lighthouse", vr::TrackedDeviceClass_TrackingReference, "LHB-00000003", "Base");
  r.devices.Scan();
  r.host.SetPicoHeightProfile(true);
  r.host.LoadRoomProfile("0 0 0  0.01 0 0  0 0 0  0 0 0  0 0 0  0 0 0  1 0 0  2 0 0");
  r.Start();
  int location = 0;
  for (int id : {1, 3, 5}) {
    auto base = MakePose();
    base.vecPosition[0] = location++;
    r.host.OnPose(id, base);
  }
  Transform x;
  x.active = true;
  r.host.Apply(x, false);
  for (double pos : {1.0, 5.0}) {
    auto tracker = MakePose();
    tracker.vecPosition[0] = pos;
    REQUIRE(r.host.OnPose(2, tracker));
    CHECK(tracker.vecWorldFromDriverTranslation[0] == doctest::Approx(std::min(0.035, pos * .01)));
    CHECK(tracker.vecWorldFromDriverTranslation[1] == 0);
  }
  auto moved = MakePose();
  moved.vecPosition[0] = 2.067;
  r.host.OnPose(5, moved);
  r.host.Apply(x, false);
  auto retained = MakePose();
  retained.vecPosition[0] = 1;
  REQUIRE(r.host.OnPose(2, retained));
  CHECK(retained.vecWorldFromDriverTranslation[0] == doctest::Approx(.01));
  moved = MakePose();
  moved.vecPosition[0] = 2.2;
  r.host.OnPose(5, moved);
  r.host.Apply(x, false);
  auto tracker = MakePose();
  REQUIRE(r.host.OnPose(2, tracker));
  CHECK(tracker.vecWorldFromDriverTranslation[1] == doctest::Approx(.014));
}

TEST_CASE("PICO lower tracker trim fades out above knee height") {
  Rig r(true);
  r.props.Add(5, "lighthouse", vr::TrackedDeviceClass_TrackingReference, "LHB-00000003", "Base");
  r.devices.Scan();
  r.host.SetPicoHeightProfile(true);
  r.host.LoadRoomProfile("0 0 0  0.01 0 0  0 0 0  0 0 0  0 0 0  0 0 0  1 0 0  2 0 0 LHR-00000001 0 0.025 0");
  r.Start();
  int location = 0;
  for (int id : {1, 3, 5}) {
    auto base = MakePose();
    base.vecPosition[0] = location++;
    r.host.OnPose(id, base);
  }
  Transform x;
  x.active = true;
  r.host.Apply(x, false);
  for (double height : {0.1, 0.6, 0.875, 1.2}) {
    auto tracker = MakePose();
    tracker.vecPosition[1] = height;
    REQUIRE(r.host.OnPose(2, tracker));
    double expected = height < 0.7 ? 0.025 : height > 1.05 ? 0.0 : 0.0125;
    CHECK(tracker.vecWorldFromDriverTranslation[1] == doctest::Approx(expected));
  }
}
TEST_CASE("PICO saved profiles require matching station and tracker serials") {
  Rig r(true);
  r.props.Add(5, "lighthouse", vr::TrackedDeviceClass_TrackingReference, "LHB-00000003", "Base");
  r.props.Add(6, "lighthouse", vr::TrackedDeviceClass_GenericTracker, "LHR-00000002", "Tracker");
  r.devices.Scan();

  std::string body = "0 0 0  0.01 0 0  0 0 0  0 0 0  0 0 0  0 0 0  1 0 0  2 0 0";
  std::string keys = "LHB-00000001 LHB-00000002 LHB-00000003 ";
  r.host.AddRoom(keys + "LHR-00000001 LHR-00000002 " + body, 1);
  body.replace(6, 4, "0.02");
  r.host.AddRoom(keys + "LHR-00000001 LHR-00000009 " + body, 2);
  r.host.AddRoom("LHB-00000009 LHB-00000002 LHB-00000003 LHR-00000001 LHR-00000002 " + body, 3);
  r.Start();
  int location = 0;
  for (int id : {1, 3, 5}) {
    auto base = MakePose();
    base.vecPosition[0] = location++;
    r.host.OnPose(id, base);
  }
  Transform x;
  x.active = true;
  r.host.Apply(x, false);
  for (double pos : {1.0, 5.0}) {
    auto tracker = MakePose();
    tracker.vecPosition[0] = pos;
    REQUIRE(r.host.OnPose(2, tracker));
    CHECK(tracker.vecWorldFromDriverTranslation[0] == doctest::Approx(std::min(0.035, pos * .01)));
  }
}

TEST_CASE("OpenHouse geometry: one transient jump, steady relocation, missing station and frame change") {
  StationSnapshot s;
  s.origin=StationOrigin::OpenHouse;
  s.room="room";
  s.held=true;
  for (int i=0;i<3;i++) {
    StationPose p;
    p.serial="LHB-"+std::to_string(i);
    p.p.x=i;
    p.generation=Generation::V1;
    s.stations.push_back(p);
  }
  PicoGeometry g;
  REQUIRE(g.Update(s,0,false));
  auto moved=s;
  moved.stations[2].p.x+=.0866;
  std::swap(moved.stations[0],moved.stations[2]);
  auto current=moved;
  CHECK(g.Update(current,1,true));
  CHECK(g.holding);
  CHECK(current.stations[0].p.x==2.);
  current=s;
  current.stations[0].p.x=.01;
  g.Update(current,2,true);
  CHECK_FALSE(g.holding);
  CHECK(current.stations[0].p.x==0.);
  current=moved;
  g.Update(current,3,true);
  current=moved;
  g.Update(current,8,true);
  CHECK_FALSE(g.holding);
  CHECK(current.stations[0].p.x==doctest::Approx(2.0866));
  current.stations.pop_back();
  CHECK_FALSE(g.Update(current,9,false));
  CHECK(current.stations.size()==2);
  current=s;
  current.stations[0].p.x=.09;
  g.Update(current,10,false);
  CHECK_FALSE(g.holding);
  CHECK(current.stations[0].p.x==.09);
  s.stations[1].generation=Generation::V2;
  CHECK_FALSE(g.Update(s,11,false));
}

TEST_CASE("PICO: live capture, rejected update, expiry and immediate in-place replacement") {
  Rig r(true);
  const auto dir=std::filesystem::temp_directory_path()/("lhsync-live-"+std::to_string(std::random_device{}()));
  REQUIRE(std::filesystem::create_directory(dir));
  auto probe=(dir/"pico-calibration").string();
  auto dest=(dir/"pico-room-1.txt").string();
  const std::string id(32,'b');
  std::string body="PICO2 2 1 LHB-00000001 LHB-00000002 LHR-00000001 0 0 0  0 0 0  0 0 0  0 0 0  0.01 0 0  0 0 0  1 0 0";
  r.host.SetProbe(probe);
  r.Start();
  for (int i:{1,3}) {
    auto p=MakePose();
    p.vecPosition[0]=(i-1)/2;
    r.host.OnPose(i,p);
  }
  Transform x;
  x.active=true;
  auto request=[&](std::string message,double expected) {
    REQUIRE(WriteFileAtomic(probe+".request",message));
    r.runtime.now+=.55;
    r.host.Apply(x,false);
    auto p=MakePose();
    REQUIRE(r.host.OnPose(2,p));
    CHECK(p.vecWorldFromDriverTranslation[0]==doctest::Approx(expected));
  };
  request("begin "+id+" 0",0);
  request("sample "+id+" 1",0);
  CHECK(r.host.SamplingRoom());
  request("apply "+id+" 1\n"+body,.01);
  CHECK_FALSE(r.host.SamplingRoom());
  std::string text;
  REQUIRE(ReadFile(dest,text));
  CHECK(text==body);
  request("",.01);
  request("begin "+id+" 0",.01);
  request("sample "+id+" 1",0);
  request("apply "+id+" 1\nbad",.01);
  REQUIRE(ReadFile(dest,text));
  CHECK(text==body);
  request("",.01);
  request("begin "+id+" 0",.01);
  request("sample "+id+" 1",0);
  r.runtime.now+=9;
  request("sample "+id+" 1",.01);
  CHECK_FALSE(r.host.SamplingRoom());
  request("",.01);
  request("begin "+id+" 0",.01);
  request("sample "+id+" 1",0);
  body.replace(body.find("0.01"),4,"0.02");
  request("apply "+id+" 1\n"+body,.02);
  REQUIRE(ReadFile(dest,text));
  CHECK(text==body);
  REQUIRE(ReadFile(probe+".state",text));
  CHECK(text.find("1 1 0 live "+id+" applied")==0);
  request("",.02);
  const std::string header="PICO3 2 1 LHB-00000001 LHB-00000002 LHR-00000001 ";
  request("begin "+id+" 0",.02);
  request("sample "+id+" 1",0);
  request("apply "+id+" 1\n"+header+"0 0 0  0 0 .11  .06 0 0  0 0 0  1 0 0",.02);
  REQUIRE(ReadFile(dest,text));
  CHECK(text==body);
  request("",.02);
  request("begin "+id+" 0",.02);
  request("sample "+id+" 1",0);
  request("apply "+id+" 1\n"+header+"0 0 0  0 0 .02  .06 0 0  0 0 0  1 0 0",.06);
  request("",.06);
  auto rotated=MakePose();
  rotated.vecPosition[0]=1;
  REQUIRE(r.host.OnPose(2,rotated));
  CHECK(rotated.qWorldFromDriverRotation.z==doctest::Approx(std::sin(.01)));
  CHECK(rotated.vecWorldFromDriverTranslation[0]==doctest::Approx(.06));
  request("begin "+id+" 0",.06);
  request("sample "+id+" 1",0);
  const std::string zones="PICO4 2 1 LHB-00000001 LHB-00000002 LHR-00000001 0 0 0  0 0 0  .01 0 0  .04 0 0 ";
  request("apply "+id+" 1\n"+zones+"0 1 0  0 .70 1.10  0 0 0  1 0 0",.05);
  request("",.05);
  for (double y : {.4,.7,.9,1.1,1.6}) {
    auto tracker=MakePose();
    tracker.vecPosition[1]=y;
    REQUIRE(r.host.OnPose(2,tracker));
    CHECK(tracker.vecWorldFromDriverTranslation[0]==doctest::Approx(y<=.7?.05:y>=1.1?.01:.03));
  }
  request("begin "+id+" 0",.05);
  request("sample "+id+" 1",0);
  request("apply "+id+" 1\n"+zones+"0 0 0  0 .70 1.10  0 0 0  1 0 0",.05);
  std::filesystem::remove(probe+".request");
  std::filesystem::remove(probe+".state");
  std::filesystem::remove(dest);
  std::filesystem::remove(dir);
}

TEST_CASE("PICO2 profiles: 2-4 stations, 1-2 trackers, no subset or duplicate keys") {
  for (int n : {2,3,4}) for (int hands : {1,2}) {
    Rig r(true);
    if (hands == 2) r.props.Add(6, "lighthouse", vr::TrackedDeviceClass_GenericTracker, "LHR-00000002", "Tracker");
    const int indices[] = {1,3,5,7};
    std::string keys, points;
    for (int i = 0; i < n; ++i) {
      auto serial = "LHB-0000000" + std::to_string(i+1);
      keys += serial + " ";
      points += std::to_string(i) + " 0 0 ";
      if (i >= 2) r.props.Add(indices[i], "lighthouse", vr::TrackedDeviceClass_TrackingReference, serial, "Base");
    }
    r.devices.Scan();
    const auto trackers = hands == 1 ? "LHR-00000001 " : "LHR-00000001 LHR-00000002 ";
    std::string prefix = "PICO2 " + std::to_string(n) + " " + std::to_string(hands) + " ";
    std::string body = "0 0 0  0 0 0  0 0 0  0 0 0  0.01 0 0 " + points;
    r.host.AddRoom(prefix + keys + trackers + body, 1);
    body.replace(body.find("0.01"), 4, "0.02");
    r.host.AddRoom(prefix + "LHB-00000002 " + keys.substr(13) + trackers + body, 2);
    r.host.AddRoom("PICO2 2 1 LHB-00000001 LHB-00000002 LHR-00000001 "
                   "0 0 0  0 0 0  0 0 0  0 0 0  0.02 0 0  0 0 0  1 0 0", 3);
    r.Start();
    for (int i = 0; i < n; ++i) {
      auto p = MakePose();
      p.vecPosition[0] = i;
      r.host.OnPose(indices[i], p);
    }
    Transform x;
    x.active = true;
    r.host.Apply(x, false);
    auto tracker = MakePose();
    REQUIRE(r.host.OnPose(2, tracker));
    CHECK(tracker.vecWorldFromDriverTranslation[0] == doctest::Approx(n == 2 ? .02 : .01));
    auto moved = MakePose();
    moved.vecPosition[0] = 0.15;
    r.host.OnPose(1, moved);
    r.host.Apply(x, false);
    tracker = MakePose();
    REQUIRE(r.host.OnPose(2, tracker));
    CHECK(tracker.vecWorldFromDriverTranslation[0] == 0);
  }
}
