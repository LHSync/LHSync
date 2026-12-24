#include "hosts/steamvr/steamvr_host.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <link.h>

#include <cstring>
#include <string>
#endif

#include <sstream>
#include "core/util/files.h"
#include <algorithm>
#include <cmath>

#include "core/link/protocol.h"
#include "platform/clock.h"

namespace lhsync {

namespace {

// q * v * conj(q) for a unit q: v + 2w(u x v) + 2 u x (u x v), u = (q.x, q.y, q.z).
V3 Rotate(const Quat &q, V3 v) {
  V3 u{q.x, q.y, q.z};
  V3 c = cross(u, v);
  V3 d = cross(u, c);
  return V3{v.x + 2 * (q.w * c.x + d.x), v.y + 2 * (q.w * c.y + d.y), v.z + 2 * (q.w * c.z + d.z)};
}

Quat FromVr(const vr::HmdQuaternion_t &q) { return Quat{q.w, q.x, q.y, q.z}; }
V3 FromVr(const double v[3]) { return V3{v[0], v[1], v[2]}; }
bool Finite(V3 v) { return std::isfinite(v.x + v.y + v.z); }

}  // namespace

// ---------------------------------------------------------------------------------------------------- OpenVrRuntime

void *OpenVrRuntime::ServerDriverHost() {
  auto *ctx = vr::VRDriverContext();
  if (!ctx) return nullptr;
  vr::EVRInitError err = vr::VRInitError_None;
  void *h = ctx->GetGenericInterface(vr::IVRServerDriverHost_Version, &err);
  return err == vr::VRInitError_None ? h : nullptr;
}

bool OpenVrRuntime::RawPoses(vr::TrackedDevicePose_t *out, uint32_t count) {
  auto *h = (vr::IVRServerDriverHost *)ServerDriverHost();
  if (!h) return false;
  h->GetRawTrackedDevicePoses(0, out, count);
  return true;
}

double OpenVrRuntime::Now() { return platform::MonotonicSeconds(); }

bool OpenVrRuntime::EnableMultipleDrivers() {
  auto *s = vr::VRSettings();
  if (!s) return false;
  vr::EVRSettingsError e = vr::VRSettingsError_None;
  bool on = s->GetBool(vr::k_pch_SteamVR_Section, vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool, &e);
  if (e == vr::VRSettingsError_None && on) return false;
  s->SetBool(vr::k_pch_SteamVR_Section, vr::k_pch_SteamVR_ActivateMultipleDrivers_Bool, true, &e);
  return e == vr::VRSettingsError_None;
}

int OpenVrRuntime::DriverInputs(void *out[InputTap::kMaxObjects], std::string *error) {
  auto *ctx = vr::VRDriverContext();
  if (!ctx) {
    *error = "no driver context";
    return 0;
  }
  auto get = [ctx](const char *version) -> void * {
    vr::EVRInitError err = vr::VRInitError_None;
    void *p = ctx->GetGenericInterface(version, &err);
    return err == vr::VRInitError_None ? p : nullptr;
  };
  if (get("IVRDriverInput_006")) {
    *error = "SteamVR has IVRDriverInput_006; the input tap reads IVRDriverInput_005 and IVRDriverInput_004";
    return 0;
  }
  int n = 0;
  for (const char *version : {"IVRDriverInput_005", "IVRDriverInput_004"})
    if (void *p = get(version)) out[n++] = p;
  if (n == 0) *error = "no IVRDriverInput_005 or IVRDriverInput_004 interface";
  return n;
}

#ifdef _WIN32
bool OpenVrRuntime::ModuleLoaded(const char *file_name) { return GetModuleHandleA(file_name) != nullptr; }
#else
namespace {
struct ModuleQuery {
  std::string name;
  bool found = false;
};

int MatchModule(dl_phdr_info *info, size_t, void *data) {
  auto *q = static_cast<ModuleQuery *>(data);
  const char *path = info->dlpi_name;
  if (!path || !*path) return 0;
  const char *base = std::strrchr(path, '/');
  base = base ? base + 1 : path;
  if (q->name == base) {
    q->found = true;
    return 1;
  }
  return 0;
}
}  // namespace

// file_name with the suffix ".dll" matches the file of the same stem with the suffix ".so".
bool OpenVrRuntime::ModuleLoaded(const char *file_name) {
  if (!file_name || !*file_name) return false;
  ModuleQuery q;
  q.name = file_name;
  if (q.name.size() > 4 && q.name.compare(q.name.size() - 4, 4, ".dll") == 0)
    q.name = q.name.substr(0, q.name.size() - 4) + ".so";
  dl_iterate_phdr(&MatchModule, &q);
  return q.found;
}
#endif

// ---------------------------------------------------------------------------------------------------- pose arithmetic

void RawPose(const vr::DriverPose_t &pose, V3 *p, Quat *q) {
  V3 head = Rotate(FromVr(pose.qRotation), FromVr(pose.vecDriverFromHeadTranslation));
  V3 local = FromVr(pose.vecPosition) + head;
  *p = Rotate(FromVr(pose.qWorldFromDriverRotation), local) + FromVr(pose.vecWorldFromDriverTranslation);
  *q = FromVr(pose.qWorldFromDriverRotation) * FromVr(pose.qRotation) * FromVr(pose.qDriverFromHeadRotation);
}

void PrependTransform(const Transform &x, vr::DriverPose_t &pose) {
  V3 t = Rotate(x.q, FromVr(pose.vecWorldFromDriverTranslation)) + x.t;
  Quat q = x.q * FromVr(pose.qWorldFromDriverRotation);
  pose.qWorldFromDriverRotation = vr::HmdQuaternion_t{q.w, q.x, q.y, q.z};
  pose.vecWorldFromDriverTranslation[0] = t.x;
  pose.vecWorldFromDriverTranslation[1] = t.y;
  pose.vecWorldFromDriverTranslation[2] = t.z;
}

// ---------------------------------------------------------------------------------------------------- SteamVrHost

SteamVrHost::SteamVrHost(lhsync::Devices &devices, SteamVrRuntime &runtime, EventSink *events)
    : devices_(devices), runtime_(runtime), events_(events) {
  for (auto &t : pose_at_) t.store(-1e18, std::memory_order_relaxed);
  for (auto &d : hand_device_) d.store(-1, std::memory_order_relaxed);
}

SteamVrHost::~SteamVrHost() { Stop(); }

void SteamVrHost::Init() {
  if (runtime_.EnableMultipleDrivers()) {
    Emit("steamvr.setting_changed", {FStr("key", "steamvr.activateMultipleDrivers"), FStr("value", "true")});
    AddWarning("restart_steamvr");
  }
  CheckSpaceCalibrator();
}

void SteamVrHost::CheckSpaceCalibrator() {
  if (runtime_.ModuleLoaded(kSpaceCalibratorModule)) AddWarning("space_calibrator_loaded");
}

HmdInfo SteamVrHost::Hmd() { return devices_.Hmd(); }

std::vector<HostDevice> SteamVrHost::Devices() { return devices_.Tracked(); }

bool SteamVrHost::Start(HostPoseSink *sink, std::string *error) {
  if (tap_.installed()) return true;
  CheckSpaceCalibrator();
  void *host = runtime_.ServerDriverHost();
  if (!host) {
    if (error) *error = "no IVRServerDriverHost_006 interface";
    Emit("steamvr.tap_failed", {FStr("reason", "no IVRServerDriverHost_006 interface")});
    return false;
  }
  sink_.store(sink, std::memory_order_release);
  if (!tap_.Install(host, this)) {
    sink_.store(nullptr, std::memory_order_release);
    if (error) *error = tap_.reason();
    Emit("steamvr.tap_failed", {FStr("reason", tap_.reason())});
    return false;
  }
  std::vector<vr::TrackedDevicePose_t> raw(vr::k_unMaxTrackedDeviceCount);
  int stored = 0;
  if (runtime_.RawPoses(raw.data(), vr::k_unMaxTrackedDeviceCount)) {
    stations_.StoreRaw(raw.data(), vr::k_unMaxTrackedDeviceCount);
    for (uint32_t i = 0; i < vr::k_unMaxTrackedDeviceCount; i++)
      if (raw[i].bPoseIsValid && devices_.kind(i) == DeviceKind::Station) stored++;
  }
  Emit("steamvr.tap_installed", {FInt("raw_station_poses", stored)});
  return true;
}

void SteamVrHost::Stop() {
  if (!tap_.installed()) return;
  tap_.Remove();
  sink_.store(nullptr, std::memory_order_release);
  if (tap_.reason().empty()) Emit("steamvr.tap_removed");
  else Emit("steamvr.tap_left", {FStr("reason", tap_.reason())});
}

bool SteamVrHost::Stations(StationSnapshot &out) { return stations_.Snapshot(devices_, out); }

void SteamVrHost::Complete(StationSnapshot &s) {
  const bool held=geometry_.holding;
  const int head=devices_.hmd_index();
  const bool pico=head>=0 && devices_.info(head).serial=="PICO_HMD" &&
                  devices_.info(head).model.find("PICO 4")==0;
  if (!pico) geometry_={};
  s.geometry_filtered=pico && geometry_.Update(s,runtime_.Now(),sampling_.load());
  // Keep the room identity during a brief occlusion. Manual matching
  // still requires geometry_filtered and only the full map can start a fit.
  const bool partial=pico && s.origin==StationOrigin::OpenHouse && s.held &&
                     s.stations.size()<3 && s.placing+(int)s.stations.size()<=3;
  filtered_=(s.geometry_filtered || partial) ? s : StationSnapshot{};
  if (geometry_.holding!=held) Emit("pico.geometry",{FBool("held",geometry_.holding)});
}

// Loaded before Start. Coordinates and displacement are in raw Lighthouse metres.
void SteamVrHost::LoadRoomProfile(const std::string &text) {
  std::atomic_store(&current_, Room{});
  sampling_.store(false);
  live_id_.clear();
  live_result_.clear();
  rooms_.clear();
  AddRoom(text, 0);
}

void SteamVrHost::AddRoom(const std::string &text, int slot) {
  RoomProfile profile_{};
  profile_.slot = slot;
  std::istringstream input(text);
  int bases = 3, hands = 2;  // Legacy profiles have fixed counts, slot 0 has no serials.
  if (slot) {
    if ((input >> std::ws).peek() == 'P') {
      std::string tag;
      if (!(input >> tag >> bases >> hands) || (tag != "PICO2" && tag != "PICO3" && tag != "PICO4") ||
          bases < 2 || bases > 4 || hands < 1 || hands > 2) return;
      profile_.zones = tag == "PICO4";
      profile_.rigid = tag == "PICO3" || profile_.zones;
    }
    auto serials = [&](std::vector<std::string> &list, int count, const char *prefix) {
      std::string id;
      for (int i = 0; i < count; ++i) {
        if (!(input >> id) || id.rfind(prefix, 0) || id.size() <= 4 ||
            std::find(list.begin(), list.end(), id) != list.end()) return false;
        list.push_back(id);
      }
      return true;
    };
    if (!serials(profile_.ids, bases, "LHB-") || !serials(profile_.hands, hands, "LHR-")) return;
  }
  profile_.bases.resize(bases);
  auto read = [&](V3 &p, double limit) {
    return (input >> p.x >> p.y >> p.z) && norm(p) <= limit;
  };
  if (!read(profile_.center, 15)) return;
  if (profile_.rigid) {
    V3 angle;
    if (!read(angle, 0.08) || !read(profile_.shift, 0.085)) return;
    profile_.correction = ToQuat(FromRotVec(angle));
    if (profile_.zones) {
      if (!read(profile_.bottom,.080) || norm(profile_.shift+profile_.bottom)>.10 ||
          !read(profile_.up,1.001) || norm(profile_.up)<.999 || !read(profile_.band,16)) return;
      if (profile_.band.y!=.70 || profile_.band.z!=1.10) return;
    }
  } else {
    for (auto &row : profile_.slope) if (!read(row, 0.05)) return;
    if (!read(profile_.shift, 0.05)) return;
  }
  for (auto &base : profile_.bases) if (!read(base, 15)) return;
  for (int i = 0; i < bases; ++i)
    for (int j = 0; j < i; ++j)
      if (norm(profile_.bases[i] - profile_.bases[j]) < 0.2) return;
  // Optional per-device residuals, in the same frame and units as the profile.
  std::string serial;
  while (input >> serial) {
    V3 delta;
    if (serial.rfind("LHR-", 0) != 0 || !read(delta, 0.04) || profile_.lower.size() >= 16) return;
    profile_.lower.push_back({serial, delta});
  }
  rooms_.push_back(std::make_shared<const RoomProfile>(std::move(profile_)));
}

bool SteamVrHost::Matches(const RoomProfile &room, const StationSnapshot &snapshot, bool retained) {
  if (snapshot.stations.size() != room.bases.size()) return false;
  if (room.slot) {
    for (const auto &id : room.hands) {
      bool found = false;
      for (uint32_t i = 0; i < Devices::kMax; ++i)
        if (devices_.kind(i) == DeviceKind::Tracked && devices_.info(i).serial == id) { found = true; break; }
      if (!found) return false;
    }
  }
  int stable = 0;
  double worst = 0;
  for (size_t i = 0; i < room.bases.size(); ++i) {
    double nearest = 1;
    for (const auto &station : snapshot.stations)
      if (!room.slot || station.serial == room.ids[i])
        nearest = std::min(nearest, norm(station.p - room.bases[i]));
    if (nearest <= 0.025) ++stable;
    worst = std::max(worst, nearest);
  }
  return worst < (retained ? 0.060 : 0.040) ||
         (room.bases.size() >= 3 && stable + 1 == (int)room.bases.size() && worst <= 0.10);
}

void SteamVrHost::LiveRequest(double now, const std::string &text, const StationSnapshot &snapshot, Room &best) {
  std::istringstream cmd(text);
  std::string action, id, tick;
  const int slot = best ? best->slot : -1;
  if (!(cmd >> action >> id >> tick) || id.size()!=32 ||
      id.find_first_not_of("0123456789abcdef")!=std::string::npos) {
    sampling_.store(false);
    live_id_.clear();
    live_result_.clear();
    return;
  }
  if (action=="begin" && id!=live_id_) {
    original_slot_=slot;
    live_id_=id;
    live_result_="ready";
    live_tick_=tick;
    live_until_=now+8;
  }
  if (id!=live_id_ || (live_result_!="ready" && live_result_!="capture")) return;
  if (now>live_until_) {
    sampling_.store(false);
    live_result_="expired";
    return;
  }
  if (action=="sample" && tick!=live_tick_) {
    live_tick_=tick;
    live_until_=now+8;
    live_result_="capture";
    sampling_.store(true);
  }
  if (action!="apply" || live_result_!="capture") return;
  // A commit is accepted once, in the same live session, only for the
  // selected room or a previously empty numbered slot.
  live_result_="rejected";
  int target=0;
  std::istringstream number(tick);
  if (!(number>>target) || target<1 || target>32 || slot!=original_slot_ ||
      (slot>0 && target!=slot) || snapshot.stations.empty() || text.size()>16384) return;
  const auto pos=probe_.find_last_of("/\\");
  const auto dest=probe_.substr(0,pos+1)+"pico-room-"+std::to_string(target)+".txt";
  if (slot<=0 && FileExists(dest)) return;
  auto split=text.find('\n');
  if (split==std::string::npos) return;
  const auto body=text.substr(split+1);
  const auto count=rooms_.size();
  AddRoom(body,target);
  if (rooms_.size()==count) return;
  auto replacement=rooms_.back();
  rooms_.pop_back();
  if (!Matches(*replacement,snapshot,false)) return;
  if (!WriteFileAtomic(dest,body)) { live_result_="write_failed"; return; }
  auto it=std::find_if(rooms_.begin(),rooms_.end(),[target](const Room &r){return r->slot==target;});
  if (it!=rooms_.end()) *it=replacement;
  else rooms_.push_back(replacement);
  best=replacement;
  live_result_="applied";
}

void SteamVrHost::Apply(const Transform &x, bool hide_unplaced) {
  const auto old = std::atomic_load(&current_);
  Room best;
  StationSnapshot snapshot;
  const double now = runtime_.Now();
  const bool check = !probe_.empty() && now >= next_probe_;
  if (check) {
    next_probe_ = now + 0.5;
    if (!mode_file_.empty() && !sampling_.load()) {
      std::string mode;
      const bool read=ReadFile(mode_file_,mode);
      if (read || !FileExists(mode_file_)) {
        const bool automatic=mode!="manual";
        if (automatic_.exchange(automatic)!=automatic)
          Emit("pico.automatic",{FBool("active",automatic)});
      }
    }
  }
  const bool automatic=automatic_.load();
  const bool probe = check && !automatic && FileExists(probe_ + ".request");
  if (!automatic && x.active && (!rooms_.empty() || probe)) {
    // Use the same geometry for solving, room matching and live calibration.
    if (filtered_.geometry_filtered) snapshot=filtered_;
    else stations_.Snapshot(devices_,snapshot);
    for (const auto &room : rooms_)
      if (Matches(*room,snapshot,old==room)) best=room;
  }
  if (check) {
    std::string text;
    if (!probe || ReadFile(probe_+".request",text) || now>live_until_)
      LiveRequest(now,text,snapshot,best);
  }
  if (old!=best) {
    std::atomic_store(&current_, best);
    Emit("pico.room_profile", {FBool("active", best!=nullptr)});
  }
  if (check && live_result_!="capture") sampling_.store(false);
  if (probe) {
    std::ostringstream out;
    out.precision(12);
    out << x.active << ' ' << (best ? best->slot : -1) << ' ' << pico_height_profile_;
    if (!live_id_.empty()) out << " live " << live_id_ << ' ' << live_result_;
    out << '\n';
    auto row = [&](V3 a) { out << a.x << ' ' << a.y << ' ' << a.z << '\n'; };
    row(x.t);
    for (V3 axis : {V3{1,0,0},V3{0,1,0},V3{0,0,1}}) row(Rotate(x.q, axis));
    for (const auto &st : snapshot.stations) { out << st.serial << ' '; row(st.p); }
    WriteFileAtomic(probe_ + ".state", out.str());
  }
  slot_.Write(x, hide_unplaced);
  if (x.active) first_unplaced_.store(-1, std::memory_order_relaxed);
}

std::vector<std::string> SteamVrHost::Warnings() {
  std::vector<std::string> w;
  {
    std::lock_guard<std::mutex> g(m_);
    w = warnings_;
  }
  if (capture_.load(std::memory_order_acquire)) {
    bool unread = false;
    for (int h = 0; h < 2; h++) {
      int i = HandDevice(h);
      unread = unread || (i >= 0 && !InputTap::Read(devices_.container((uint32_t)i), nullptr));
    }
    if (unread) w.push_back("relay_restart");
  }
  return w;
}

int SteamVrHost::HandDevice(int hand) {
  int kept = hand_device_[hand].load(std::memory_order_relaxed);
  if (kept >= 0 && devices_.hand_of((uint32_t)kept) == hand &&
      runtime_.Now() - pose_at_[kept].load(std::memory_order_relaxed) < kHandKeepS)
    return kept;
  int best = -1;
  double best_t = 0;
  for (uint32_t i = 0; i < lhsync::Devices::kMax; i++) {
    if (devices_.hand_of(i) != hand) continue;
    double t = pose_at_[i].load(std::memory_order_relaxed);
    if (best >= 0 && t <= best_t) continue;
    best = (int)i;
    best_t = t;
  }
  hand_device_[hand].store(best, std::memory_order_relaxed);
  return best;
}

bool SteamVrHost::SetInputCapture(bool on, std::string *error) {
  std::lock_guard<std::mutex> g(input_m_);
  if (!on) {
    if (!input_.installed()) return true;
    input_.Remove();
    capture_.store(false, std::memory_order_release);
    devices_.ReadControllers(false);
    // components and updates: what the tap read since the process started.
    std::vector<Field> read = {FInt("components", InputTap::components()),
                               FInt("updates", (int64_t)InputTap::updates())};
    if (input_.reason().empty()) {
      Emit("steamvr.input_tap_removed", read);
    } else {
      read.insert(read.begin(), FStr("reason", input_.reason()));
      Emit("steamvr.input_tap_left", read);
    }
    return true;
  }
  if (input_.installed()) return true;
  void *objects[InputTap::kMaxObjects] = {};
  std::string reason;
  int n = runtime_.DriverInputs(objects, &reason);
  if (n > 0 && !input_.Install(objects, n)) {
    reason = input_.reason();
    n = 0;
  }
  if (n <= 0) {
    if (error) *error = reason;
    return false;
  }
  devices_.ReadControllers(true);
  capture_.store(true, std::memory_order_release);
  Emit("steamvr.input_tap_installed", {FInt("interfaces", n), FInt("components", InputTap::components())});
  return true;
}

void SteamVrHost::Hands(HostHand out[2]) {
  out[0] = out[1] = HostHand();
  if (!capture_.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> g(input_m_);
  double now = runtime_.Now();
  for (int h = 0; h < 2; h++) {
    int i = HandDevice(h);
    if (i < 0) continue;
    HostHand &o = out[h];
    o.device = i;
    InputTap::Values v;
    if (!InputTap::Read(devices_.container((uint32_t)i), &v)) continue;
    o.inputs = true;
    auto on = [&v](InputTap::Field f) { return v.v[f] >= 0.5f; };
    float force = v.v[InputTap::kTrackpadForce];
    if (!pad_down_[h]) {
      if (force >= kPadDown) {
        pad_down_[h] = true;
        pad_since_[h] = now;
      }
    } else if (force <= kPadUp && now - pad_since_[h] > kPadHoldS) {
      pad_down_[h] = false;
    }
    if (on(InputTap::kSystemClick)) o.buttons |= kRelaySystem;
    if (on(InputTap::kAClick)) o.buttons |= kRelayA;
    if (on(InputTap::kBClick)) o.buttons |= kRelayB;
    if (on(InputTap::kThumbstickClick)) o.buttons |= kRelayThumbstick;
    if (pad_down_[h] || on(InputTap::kTrackpadClick)) o.buttons |= kRelayTrackpad;
    if (on(InputTap::kTriggerClick)) o.buttons |= kRelayTrigger;
    if (on(InputTap::kTrackpadTouch)) o.buttons |= kRelayTrackpadTouch;
    if (devices_.charging((uint32_t)i)) o.buttons |= kRelayCharging;
    o.trigger = v.v[InputTap::kTriggerValue];
    o.grip = v.Has(InputTap::kGripValue) ? v.v[InputTap::kGripValue] : v.v[InputTap::kGripForce];
    o.stick_x = v.v[InputTap::kThumbstickX];
    o.stick_y = v.v[InputTap::kThumbstickY];
    o.pad_x = v.v[InputTap::kTrackpadX];
    o.pad_y = v.v[InputTap::kTrackpadY];
    o.battery = devices_.battery((uint32_t)i);
  }
}

HostStats SteamVrHost::Stats() {
  HostStats s;
  s.section = "tap";
  s.flags.push_back({"installed", tap_.installed()});
  if (anchor_collect_.load()) {
    s.flags.push_back({"hand_active", paired_.load()>=0});
    s.flags.push_back({"hand_recent", recent_.load()});
    s.numbers.push_back({"hand_device", (double)paired_.load()});
    s.numbers.push_back({"hand_median_mm", residual_.load()});
    s.numbers.push_back({"hand_lead_ms", lead_.load()*1000});
  }
  s.numbers.push_back({"calls", (double)tap_.calls()});
  s.numbers.push_back({"hmd_poses", (double)hmd_poses_.load(std::memory_order_relaxed)});
  s.numbers.push_back({"lighthouse_poses", (double)lighthouse_poses_.load(std::memory_order_relaxed)});
  s.numbers.push_back({"moved", (double)moved_.load(std::memory_order_relaxed)});
  s.numbers.push_back({"hidden", (double)hidden_.load(std::memory_order_relaxed)});
  s.numbers.push_back({"ns_per_call", tap_.ns_per_call()});
  if (capture_.load(std::memory_order_acquire)) {
    s.flags.push_back({"input", true});
    s.numbers.push_back({"input_components", (double)InputTap::components()});
    s.numbers.push_back({"input_updates", (double)InputTap::updates()});
  }
  return s;
}

void SteamVrHost::StartApp() {
  std::string detail;
  AppLauncher::Result r = app_.Start(&detail);
  if (r == AppLauncher::Result::Done) return;
  std::vector<Field> f = {FStr("result", AppLauncher::ResultName(r))};
  if (!detail.empty()) f.push_back(FStr(r == AppLauncher::Result::Missing ? "path" : "error", detail));
  Emit("steamvr.app_start", f);
}

bool SteamVrHost::OnPose(uint32_t device, vr::DriverPose_t &pose) {
  DeviceKind kind = devices_.kind(device);
  HostPoseSink *sink = sink_.load(std::memory_order_acquire);

  // 1. HMD
  if (kind == DeviceKind::Hmd) {
    hmd_poses_.fetch_add(1, std::memory_order_relaxed);
    if (pose.poseIsValid && sink) {
      V3 p;
      Quat q;
      RawPose(pose, &p, &q);
      if (anchor_collect_.load() && pose.deviceIsConnected && pose.result==vr::TrackingResult_Running_OK)
        AnchorPose(-2,runtime_.Now(),p,q);
      if (Finite(p)) sink->OnHeadPose(runtime_.Now() + pose.poseTimeOffset, q, p);
    }
    return false;
  }
  if (kind==DeviceKind::Other && anchor_collect_.load() && pose.poseIsValid && pose.deviceIsConnected &&
      pose.result==vr::TrackingResult_Running_OK && devices_.info(device).device_class==vr::TrackedDeviceClass_Controller &&
      (devices_.info(device).serial=="PICO_RIGHT" || devices_.info(device).serial=="PICO_CONTROLLER_RIGHT")) {
    V3 p;
    Quat q;
    RawPose(pose,&p,&q);
    AnchorPose(-1,runtime_.Now(),p,q);
  }
  if (kind != DeviceKind::Station && kind != DeviceKind::Tracked) return false;
  lighthouse_poses_.fetch_add(1, std::memory_order_relaxed);

  // 2. Base station
  if (kind == DeviceKind::Station) {
    if (pose.poseIsValid && pose.deviceIsConnected && pose.result == vr::TrackingResult_Running_OK) {
      V3 p;
      Quat q;
      RawPose(pose, &p, &q);
      if (PlausiblePose(p, q)) stations_.Store(device, p, q);
    }
  }

  // 3. Controller or tracker
  if (kind == DeviceKind::Tracked && pose.poseIsValid && pose.result == vr::TrackingResult_Running_OK && sink) {
    V3 p;
    Quat q;
    RawPose(pose, &p, &q);
    double now = runtime_.Now();
    if (anchor_collect_.load() && pose.deviceIsConnected &&
        devices_.info(device).device_class==vr::TrackedDeviceClass_GenericTracker)
      AnchorPose((int)device,now,p,q);
    if (capture_.load(std::memory_order_relaxed)) pose_at_[device].store(now, std::memory_order_relaxed);
    if (Finite(p)) sink->OnDevicePose((int)device, now + pose.poseTimeOffset, p, q);
  }

  // 4. Transform or hide
  TransformSlot::Value v = slot_.Read();
  if (v.x.active) {
    // PICO Connect predicts its controllers ahead of Lighthouse. Keep the
    // original measurements for the solver and advance only tracker output.
    if (automatic_.load() && kind==DeviceKind::Tracked && pose.poseIsValid && pose.deviceIsConnected &&
        pose.result==vr::TrackingResult_Running_OK && devices_.info(device).device_class==vr::TrackedDeviceClass_GenericTracker) {
      const double speed=norm(FromVr(pose.vecVelocity));
      if (speed>0 && std::isfinite(speed)) {
        const double dt=std::min(lead_.load(),.06/speed);
        for (int i=0;i<3;++i) pose.vecPosition[i]+=dt*pose.vecVelocity[i];
      }
    }
    if (!automatic_.load() && kind == DeviceKind::Tracked && pose.poseIsValid && pose.deviceIsConnected &&
        pose.result == vr::TrackingResult_Running_OK &&
        devices_.info(device).device_class == vr::TrackedDeviceClass_GenericTracker) {
      const int head = devices_.hmd_index();
      if (head >= 0 && devices_.info(head).serial == "PICO_HMD" &&
          devices_.info(head).model.find("PICO 4") == 0) {
        constexpr double lead_seconds = 0.030;
        constexpr double max_shift_m = 0.080;
        const V3 velocity = FromVr(pose.vecVelocity);
        const double speed = norm(velocity);
        if (std::isfinite(speed) && speed > 0) {
          const double dt = std::min(lead_seconds, max_shift_m / speed);
          for (int i = 0; i < 3; ++i) pose.vecPosition[i] += pose.vecVelocity[i] * dt;
        }
        if (sampling_.load()) {
          // Keep the normal latency compensation, but measure without the old room correction.
        } else if (auto selected = std::atomic_load(&current_)) {
          const auto &profile_ = *selected;
          V3 position;
          Quat orientation;
          RawPose(pose, &position, &orientation);
          V3 relative = position - profile_.center;
          V3 shift = profile_.shift;
          if (profile_.rigid) {
            shift += Rotate(profile_.correction, relative) - relative;
            if (profile_.zones) {
              const auto &band=profile_.band;
              const double h=dot(profile_.up,position)+band.x;
              const double u=std::clamp((band.z-h)/(band.z-band.y),0.0,1.0);
              shift+=profile_.bottom*(u*u*(3.0-2.0*u));
            }
          } else {
            for (int i = 0; i < 3; ++i) shift += profile_.slope[i] * relative[i];
          }
          const double limit = profile_.rigid ? 0.120 : 0.035;
          const double length = norm(shift);
          if (length > limit) shift = shift * (limit / length);
          if (Finite(shift)) {
            if (profile_.rigid) {
              // Rotate the tracking frame about the fitted center, not the driver origin.
              v.x.t += Rotate(v.x.q, position + shift - Rotate(profile_.correction, position));
              v.x.q = v.x.q * profile_.correction;
            } else {
              v.x.t += Rotate(v.x.q, shift);
            }
          }
          for (const auto &trim : profile_.lower) {
            if (trim.serial != devices_.info(device).serial) continue;
            const double height = (Rotate(v.x.q, position) + v.x.t).y;
            if (!std::isfinite(height)) break;
            const double t = std::clamp((1.05 - height) / 0.35, 0.0, 1.0);
            v.x.t += Rotate(v.x.q, trim.delta) * (t * t * (3.0 - 2.0 * t));
            break;
          }
        } else if (pico_height_profile_) {
          // Local PICO calibration in metres, interpolated in headset space.
          V3 position;
          Quat orientation;
          RawPose(pose, &position, &orientation);
          const double height = (Rotate(v.x.q, position) + v.x.t).y;
          if (std::isfinite(height)) {
            const double low = std::clamp((1.0 - height) / 0.42, 0.0, 1.0);
            const double high = std::clamp((height - 1.1) / 0.50, 0.0, 1.0);
            v.x.t.y += 0.005 + 0.009 * low + 0.004 * high;
          }
        }
      }
    }
    PrependTransform(v.x, pose);
    moved_.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  if (!v.hide || kind == DeviceKind::Station) return false;
  double now = runtime_.Now();
  double since = first_unplaced_.load(std::memory_order_relaxed);
  if (since < 0) {
    first_unplaced_.compare_exchange_strong(since, now, std::memory_order_relaxed);
    since = first_unplaced_.load(std::memory_order_relaxed);
  }
  if (now - since > kHideFor) {
    const int head=devices_.hmd_index();
    if (!automatic_.load() || head<0 || devices_.info(head).serial!="PICO_HMD") return false;
    // Never publish raw Lighthouse coordinates as headset-space tracker poses
    // when the user has asked to hide unaligned devices.
  }
  pose.poseIsValid = false;
  pose.result = vr::TrackingResult_Running_OutOfRange;
  hidden_.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void SteamVrHost::AddWarning(const std::string &code) {
  std::lock_guard<std::mutex> g(m_);
  if (std::find(warnings_.begin(), warnings_.end(), code) == warnings_.end()) warnings_.push_back(code);
}

void SteamVrHost::Emit(const char *code, std::vector<Field> fields) {
  if (!events_) return;
  Event e{runtime_.Now(), code, std::move(fields)};
  events_->OnEvent(e);
}

}  // namespace lhsync
