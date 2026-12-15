#include "hosts/monado/monado_host.h"

#include <stdlib.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "core/util/files.h"
#include "core/util/strings.h"
#include "hosts/monado/lighthousedb.h"
#include "hosts/monado/openxr_session.h"
#include "hosts/monado/runtime_manifest.h"
#include "platform/clock.h"
#include "platform/paths.h"
#include "platform/process.h"

namespace lhsync {
namespace monado {

namespace {

bool IsLighthouseSerial(const std::string &s) { return s.rfind("LHR-", 0) == 0; }

std::string Text(const char *s) { return s ? s : ""; }

const char *XrResultText(XrResult r) {
  switch (r) {
    case XR_ERROR_RUNTIME_UNAVAILABLE: return "runtime_unavailable";
    case XR_ERROR_RUNTIME_FAILURE: return "runtime_failure";
    case XR_ERROR_EXTENSION_NOT_PRESENT: return "extension_not_present";
    case XR_ERROR_FORM_FACTOR_UNAVAILABLE: return "form_factor_unavailable";
    case XR_ERROR_FUNCTION_UNSUPPORTED: return "function_unsupported";
    case XR_ERROR_INITIALIZATION_FAILED: return "initialization_failed";
    case XR_ERROR_INSTANCE_LOST: return "instance_lost";
    default: return "error";
  }
}

}  // namespace

Rigid FromMnd(const mnd_pose_t &p) {
  return Rigid{Quat{p.orientation.w, p.orientation.x, p.orientation.y, p.orientation.z},
               V3{p.position.x, p.position.y, p.position.z}};
}

mnd_pose_t ToMnd(const Rigid &r) {
  mnd_pose_t p;
  Quat q = Normalized(r.q);
  p.orientation.x = (float)q.x;
  p.orientation.y = (float)q.y;
  p.orientation.z = (float)q.z;
  p.orientation.w = (float)q.w;
  p.position.x = (float)r.p.x;
  p.position.y = (float)r.p.y;
  p.position.z = (float)r.p.z;
  return p;
}

// ---------------------------------------------------------------------------------------------------- Core

struct MonadoHost::Core {
  explicit Core(MonadoHostOptions o) : opt(std::move(o)), db(opt.lighthousedb_path) {}

  MonadoHostOptions opt;

  // Thread control.
  std::mutex life_m;
  std::thread thread;
  bool opened = false;
  std::atomic<bool> quit{false}, blocking{false};

  // Events. closed: Close returned; no event is emitted after it.
  std::mutex events_m;
  bool closed = false;

  // Runtime thread only.
  std::unique_ptr<XrApi> xr;
  std::unique_ptr<OpenXrSession> session;
  double next_connect = 0, next_devices = 0, next_offsets = 0;
  bool said_no_runtime = false;
  std::string streamer;  // StreamerId at the last connection
  struct Dev {
    XrDevice xr;
    uint32_t origin = UINT32_MAX;
    bool hmd = false, lighthouse = false;
    int id = 0;  // HostDevice::id of a lighthouse device
  };
  std::vector<Dev> devs;
  std::map<std::string, int> id_of;  // serial -> HostDevice::id; kept for the process
  int next_id = 1;
  double rate_since = 0;
  uint64_t rate_count = 0;

  // libmonado: the object, its connection and the offsets written. Lock order: mnd_m before m.
  std::mutex mnd_m;
  std::unique_ptr<MonadoApi> mnd;
  bool mnd_connected = false;
  std::map<uint32_t, Rigid> written;        // origin -> offset written by this host
  std::map<uint32_t, double> changed_event;  // origin -> time of the last origin_offset_changed event
  std::atomic<uint64_t> writes{0};

  // State the callers read.
  mutable std::mutex m;
  bool session_running = false;
  HmdInfo hmd;
  std::vector<HostDevice> devices;
  std::vector<uint32_t> lh_origins;       // tracking origins that hold a lighthouse device
  std::map<uint32_t, std::string> origin_names;
  std::map<uint32_t, Rigid> found;  // origin -> offset read before this host wrote it
  std::map<uint32_t, Rigid> cur;    // origin -> offset in force
  Rigid stage;
  std::vector<std::string> warnings;
  std::atomic<double> poses_per_s{0};

  // Sink. held while a sink call runs.
  std::mutex sink_m;
  HostPoseSink *sink = nullptr;
  std::atomic<bool> started{false};

  // Stations (callers' thread).
  std::mutex db_m;
  LighthouseDbFile db;

  double Now() const { return opt.clock ? opt.clock() : platform::MonotonicSeconds(); }

  void Emit(const char *code, std::vector<Field> fields = {}) {
    std::lock_guard<std::mutex> g(events_m);
    if (closed || !opt.events) return;
    opt.events->OnEvent(Event{Now(), code, std::move(fields)});
  }

  void AddWarning(const std::string &code) {
    std::lock_guard<std::mutex> g(m);
    if (std::find(warnings.begin(), warnings.end(), code) == warnings.end()) warnings.push_back(code);
  }

  void NoRuntime(const std::string &reason) {
    if (said_no_runtime) return;
    said_no_runtime = true;
    Emit("monado.no_runtime", {FStr("reason", reason), FNum("retry_s", kRetryS, 0)});
  }

  // ---------------------------------------------------------------- runtime thread

  void Loop() {
    while (!quit.load()) {
      double now = Now();
      Step(now);
      int ms = 100;
      if (session && session->open()) ms = session->running() ? (int)(kPollS * 1000) : 50;
      for (int left = ms; left > 0 && !quit.load(); left -= 20) platform::SleepMs(std::min(left, 20));
    }
    Lose(Now(), false);
  }

  void Step(double now) {
    if (quit.load()) return;
    if (!session || !session->open()) {
      if (now < next_connect) return;
      next_connect = now + kRetryS;
      Connect(now);
      return;
    }
    if (!session->Pump()) {
      Emit("monado.session_lost", {FNum("retry_s", kRetryS, 0)});
      Lose(now, true);
      return;
    }
    if (now >= next_devices) {
      next_devices = now + kDevicesEveryS;
      ReadDevices();
    }
    if (now >= next_offsets) {
      next_offsets = now + kOffsetsEveryS;
      ReadOffsets();
    }
    bool running = session->running();
    {
      std::lock_guard<std::mutex> g(m);
      session_running = running;
    }
    if (running) Poll(now);
  }

  void Connect(double now) {
    std::string err;
    if (!xr) {
      if (opt.open_xr) xr = opt.open_xr(&err);
      else err = "no OpenXR loader";
      if (!xr) {
        NoRuntime(err);
        return;
      }
    }
    {
      std::lock_guard<std::mutex> g(mnd_m);
      if (!mnd) {
        if (opt.open_monado) mnd = opt.open_monado(&err);
        else err = "no libmonado";
        if (!mnd) {
          NoRuntime(err);
          return;
        }
      }
    }
    if (!session) session = std::make_unique<OpenXrSession>(*xr);
    std::string step;
    blocking.store(true);
    if (quit.load()) {
      blocking.store(false);
      return;
    }
    XrResult r = session->Open(&step);
    blocking.store(false);
    if (quit.load()) {
      session->Close();
      return;
    }
    if (XR_FAILED(r)) {
      NoRuntime(step + " " + XrResultText(r) + " (" + std::to_string((int)r) + ")");
      return;
    }
    bool ok;
    {
      std::lock_guard<std::mutex> g(mnd_m);
      ok = mnd_connected = mnd->Connect();
    }
    if (!ok) {
      session->Close();
      NoRuntime("libmonado cannot connect to the runtime service");
      return;
    }
    said_no_runtime = false;
    streamer = Streamer();
    next_devices = now;
    next_offsets = now;
    rate_since = now;
    rate_count = 0;
    Emit("monado.connected", {FStr("runtime", session->runtime_name()), FStr("streamer", streamer)});
    ReadDevices();
    ReadOffsets();
  }

  std::string Streamer() {
    std::vector<std::string> texts;
    if (session) texts.push_back(session->runtime_name());
    if (opt.runtime_texts) {
      std::vector<std::string> more = opt.runtime_texts();
      texts.insert(texts.end(), more.begin(), more.end());
    }
    return StreamerId(texts);
  }

  // Closes the session and libmonado's root; offsets written are restored first.
  void Lose(double now, bool retry) {
    {
      std::lock_guard<std::mutex> g(mnd_m);
      RestoreLocked("session_end");
      if (mnd && mnd_connected) mnd->Disconnect();
      mnd_connected = false;
      written.clear();
      std::lock_guard<std::mutex> g2(m);
      hmd = HmdInfo();
      devices.clear();
      lh_origins.clear();
      origin_names.clear();
      found.clear();
      cur.clear();
      stage = Rigid();
      session_running = false;
    }
    devs.clear();
    if (session) session->Close();
    if (retry) next_connect = now + kRetryS;
    poses_per_s.store(0);
  }

  void ReadDevices() {
    std::vector<XrDevice> list;
    bool changed = false;
    if (!session->Devices(&list, &changed)) list.clear();

    struct M {
      std::string name, serial;
      uint32_t origin = UINT32_MAX;
    };
    std::vector<M> ms;
    int32_t head = -1;
    std::map<uint32_t, std::string> names;
    std::set<uint32_t> lh;
    std::map<uint32_t, Rigid> offsets;
    {
      std::lock_guard<std::mutex> g(mnd_m);
      if (!mnd || !mnd_connected) return;
      uint32_t n = 0, no = 0;
      if (mnd->DeviceCount(&n) != MND_SUCCESS) n = 0;
      if (mnd->TrackingOriginCount(&no) != MND_SUCCESS) no = 0;
      for (uint32_t i = 0; i < no; i++) {
        const char *s = nullptr;
        if (mnd->TrackingOriginName(i, &s) == MND_SUCCESS) names[i] = Text(s);
      }
      if (mnd->DeviceFromRole("head", &head) != MND_SUCCESS) head = -1;
      ms.resize(n);
      for (uint32_t i = 0; i < n; i++) {
        uint32_t id = 0;
        const char *name = nullptr, *serial = nullptr;
        if (mnd->DeviceInfo(i, &id, &name) != MND_SUCCESS) name = nullptr;
        if (mnd->DeviceString(i, MND_PROPERTY_SERIAL_STRING, &serial) != MND_SUCCESS) serial = nullptr;
        uint32_t o = UINT32_MAX;
        if (mnd->DeviceU32(i, MND_PROPERTY_TRACKING_ORIGIN_U32, &o) != MND_SUCCESS) o = UINT32_MAX;
        ms[i] = M{Text(name), Text(serial), o};
        if (IsLighthouseSerial(ms[i].serial) && o != UINT32_MAX) lh.insert(o);
      }
      for (uint32_t o : lh) {
        mnd_pose_t p;
        if (mnd->TrackingOriginOffset(o, &p) == MND_SUCCESS) offsets[o] = FromMnd(p);
      }
    }

    std::vector<Dev> next;
    for (const XrDevice &x : list) {
      Dev d;
      d.xr = x;
      for (size_t i = 0; i < ms.size(); i++) {
        bool same = !x.serial.empty() ? ms[i].serial == x.serial : ms[i].name == x.name;
        if (!same) continue;
        d.origin = ms[i].origin;
        d.hmd = (int32_t)i == head;
        break;
      }
      d.lighthouse = IsLighthouseSerial(x.serial);
      if (d.lighthouse && !d.hmd) {
        auto it = id_of.find(x.serial);
        if (it == id_of.end()) it = id_of.emplace(x.serial, next_id++).first;
        d.id = it->second;
      }
      next.push_back(d);
    }

    HmdInfo h;
    if (head >= 0 && (size_t)head < ms.size()) {
      const M &hm = ms[(size_t)head];
      h.present = true;
      h.model = hm.name;
      h.serial = hm.serial;
      h.lighthouse_tracked = IsLighthouseSerial(hm.serial) || (hm.origin != UINT32_MAX && lh.count(hm.origin) > 0);
      h.streamer = streamer;
    }
    std::vector<HostDevice> hd;
    for (const Dev &d : next)
      if (d.lighthouse && !d.hmd) hd.push_back(HostDevice{d.id, d.xr.serial, ""});
    std::sort(hd.begin(), hd.end(), [](const HostDevice &a, const HostDevice &b) { return a.id < b.id; });

    std::vector<std::string> new_devices;
    {
      std::lock_guard<std::mutex> g(m);
      if (changed) {
        for (const HostDevice &d : hd) {
          bool had = false;
          for (const HostDevice &o : devices) had = had || o.id == d.id;
          if (!had) new_devices.push_back(d.serial);
        }
      }
      hmd = h;
      devices = hd;
      lh_origins.assign(lh.begin(), lh.end());
      origin_names = names;
      for (auto &kv : offsets) {
        if (!found.count(kv.first)) found[kv.first] = kv.second;
        cur[kv.first] = kv.second;
      }
    }
    devs = std::move(next);
    if (changed) Emit("monado.devices", {FInt("xdevs", (int64_t)list.size()), FInt("lighthouse", (int64_t)hd.size()),
                                         FInt("lighthouse_origins", (int64_t)lh.size()), FBool("hmd", h.present)});
  }

  void ReadOffsets() {
    std::lock_guard<std::mutex> g(mnd_m);
    if (!mnd || !mnd_connected) return;
    mnd_pose_t p;
    bool have_stage = mnd->ReferenceSpaceOffset(MND_SPACE_REFERENCE_TYPE_STAGE, &p) == MND_SUCCESS;
    Rigid st = have_stage ? FromMnd(p) : Rigid();
    std::vector<uint32_t> origins;
    {
      std::lock_guard<std::mutex> g2(m);
      origins = lh_origins;
    }
    std::map<uint32_t, Rigid> now_off;
    for (uint32_t o : origins)
      if (mnd->TrackingOriginOffset(o, &p) == MND_SUCCESS) now_off[o] = FromMnd(p);
    std::lock_guard<std::mutex> g2(m);
    if (have_stage) stage = st;
    for (auto &kv : now_off) {
      if (!found.count(kv.first)) found[kv.first] = kv.second;
      cur[kv.first] = kv.second;
    }
  }

  void Poll(double now) {
    Rigid st;
    std::map<uint32_t, Rigid> offsets;
    {
      std::lock_guard<std::mutex> g(m);
      st = stage;
      offsets = cur;
    }
    XrTime t = session->TimeAt(now);
    uint64_t n = 0;
    {
      std::lock_guard<std::mutex> g(sink_m);
      for (const Dev &d : devs) {
        if (!d.hmd && !d.lighthouse) continue;
        Rigid loc;
        if (!session->Locate(d.xr.space, t, &loc)) continue;
        Rigid global = st * loc;
        n++;
        if (!sink) continue;
        if (d.hmd) {
          sink->OnHeadPose(now, global.q, global.p);
        } else {
          auto it = offsets.find(d.origin);
          Rigid raw = it == offsets.end() ? global : Inverse(it->second) * global;
          sink->OnDevicePose(d.id, now, raw.p, raw.q);
        }
      }
    }
    rate_count += n;
    if (now - rate_since >= 1) {
      poses_per_s.store(rate_count / (now - rate_since));
      rate_since = now;
      rate_count = 0;
    }
  }

  // ---------------------------------------------------------------- offsets (any thread, mnd_m held)

  std::string OriginName(uint32_t o) {
    std::lock_guard<std::mutex> g(m);
    auto it = origin_names.find(o);
    return it == origin_names.end() ? std::to_string(o) : it->second;
  }

  bool WriteLocked(uint32_t o, const Rigid &r) {
    mnd_pose_t p = ToMnd(r);
    if (mnd->SetTrackingOriginOffset(o, &p) != MND_SUCCESS) return false;
    writes.fetch_add(1);
    std::lock_guard<std::mutex> g(m);
    cur[o] = FromMnd(p);
    return true;
  }

  void RestoreLocked(const char *why) {
    if (!mnd || !mnd_connected) {
      written.clear();
      return;
    }
    for (auto &kv : written) {
      Rigid back;
      {
        std::lock_guard<std::mutex> g(m);
        auto it = found.find(kv.first);
        if (it == found.end()) continue;
        back = it->second;
      }
      bool ok = WriteLocked(kv.first, back);
      Emit("monado.origin_offset_restored", {FStr("origin", OriginName(kv.first)), FStr("reason", why),
                                             FBool("ok", ok)});
    }
    written.clear();
  }

  void Apply(const Transform &x) {
    std::lock_guard<std::mutex> g(mnd_m);
    if (!mnd || !mnd_connected) return;
    if (!x.active) {
      RestoreLocked("inactive");
      return;
    }
    std::vector<uint32_t> origins;
    {
      std::lock_guard<std::mutex> g2(m);
      origins = lh_origins;
    }
    Rigid want = FromMnd(ToMnd(Rigid{x.q, x.t}));
    double now = Now();
    for (uint32_t o : origins) {
      auto w = written.find(o);
      bool force = w == written.end();
      if (!force) {
        mnd_pose_t p;
        if (mnd->TrackingOriginOffset(o, &p) == MND_SUCCESS) {
          Rigid live = FromMnd(p);
          if (Moved(live, w->second, kChangedMoveM, kChangedTurnDeg)) {
            force = true;
            AddWarning("origin_offset_changed");
            auto e = changed_event.find(o);
            if (e == changed_event.end() || now - e->second >= kChangedEventEveryS) {
              changed_event[o] = now;
              Emit("monado.origin_offset_changed",
                   {FStr("origin", OriginName(o)), FNum("moved_mm", norm(live.p - w->second.p) * 1000, 1),
                    FNum("turned_deg", QuatDeg(Normalized(live.q), Normalized(w->second.q)), 2)});
            }
          }
        }
      }
      if (!force && !Moved(want, w->second, kWriteMoveM, kWriteTurnDeg)) continue;
      bool first = w == written.end();
      if (WriteLocked(o, want)) {
        written[o] = want;
        if (first) Emit("monado.origin_offset_set", {FStr("origin", OriginName(o))});
      } else if (first) {
        Emit("monado.origin_offset_failed", {FStr("origin", OriginName(o))});
      }
    }
  }
};

// ---------------------------------------------------------------------------------------------------- MonadoHost

MonadoHostOptions DefaultMonadoHostOptions(EventSink *events) {
  MonadoHostOptions o;
  o.events = events;
  auto manifest = [] {
    return FindRuntimeManifest([](const char *n) -> const char * { return getenv(n); },
                               [](const std::string &p) { return access(p.c_str(), R_OK) == 0; });
  };
  o.open_xr = [](std::string *error) { return LoadXrApi(error); };
  o.open_monado = [manifest](std::string *error) -> std::unique_ptr<MonadoApi> {
    std::string path = manifest();
    if (path.empty()) {
      if (error) *error = "no active OpenXR runtime manifest";
      return nullptr;
    }
    std::string text;
    if (!ReadFile(path, text)) {
      if (error) *error = "the runtime manifest cannot be read: " + platform::LogPath(path);
      return nullptr;
    }
    std::string lib = LibMonadoPath(path, text);
    if (lib.empty()) {
      if (error) *error = "the runtime manifest names no MND_libmonado_path: " + platform::LogPath(path);
      return nullptr;
    }
    return LoadMonadoApi(lib, error);
  };
  o.runtime_texts = [manifest] {
    std::vector<std::string> t;
    std::string path = manifest();
    if (path.empty()) return t;
    t.push_back(path);
    std::string text;
    if (ReadFile(path, text)) {
      t.push_back(RuntimeName(text));
      t.push_back(LibMonadoPath(path, text));
    }
    return t;
  };
  o.lighthousedb_path = DefaultLighthouseDbPath();
  std::string dir = platform::ExecutableDir();
  o.app_path = dir.empty() ? std::string() : dir + "/lhsync";
  o.has_display = [] {
    const char *x = getenv("DISPLAY");
    const char *w = getenv("WAYLAND_DISPLAY");
    return (x && *x) || (w && *w);
  };
  return o;
}

MonadoHost::MonadoHost(MonadoHostOptions options) : core_(std::make_shared<Core>(std::move(options))) {}

MonadoHost::~MonadoHost() { Close(); }

void MonadoHost::Open() {
  std::lock_guard<std::mutex> g(core_->life_m);
  if (core_->opened) return;
  core_->opened = true;
  std::shared_ptr<Core> c = core_;
  core_->thread = std::thread([c] { c->Loop(); });
}

void MonadoHost::Close() {
  Core &c = *core_;
  {
    std::lock_guard<std::mutex> g(c.life_m);
    c.quit.store(true);
    if (c.thread.joinable()) {
      if (c.blocking.load()) c.thread.detach();
      else c.thread.join();
    }
  }
  {
    std::lock_guard<std::mutex> g(c.sink_m);
    c.sink = nullptr;
    c.started.store(false);
  }
  if (!c.blocking.load()) {
    std::lock_guard<std::mutex> g(c.mnd_m);
    c.RestoreLocked("close");
  }
  std::lock_guard<std::mutex> g(c.events_m);
  c.closed = true;
}

bool MonadoHost::blocked() const { return core_->blocking.load(); }

void MonadoHost::Step(double now) { core_->Step(now); }

HmdInfo MonadoHost::Hmd() {
  if (core_->opt.open_on_first_call) Open();
  std::lock_guard<std::mutex> g(core_->m);
  return core_->hmd;
}

std::vector<HostDevice> MonadoHost::Devices() {
  if (core_->opt.open_on_first_call) Open();
  std::lock_guard<std::mutex> g(core_->m);
  return core_->devices;
}

bool MonadoHost::Start(HostPoseSink *sink, std::string *error) {
  (void)error;
  if (core_->opt.open_on_first_call) Open();
  std::lock_guard<std::mutex> g(core_->sink_m);
  core_->sink = sink;
  core_->started.store(true);
  return true;
}

void MonadoHost::Stop() {
  Core &c = *core_;
  {
    std::lock_guard<std::mutex> g(c.sink_m);
    if (!c.started.load()) return;
    c.sink = nullptr;
    c.started.store(false);
  }
  std::lock_guard<std::mutex> g(c.mnd_m);
  c.RestoreLocked("stop");
}

bool MonadoHost::Stations(StationSnapshot &out) {
  std::vector<StationPose> list;
  {
    std::lock_guard<std::mutex> g(core_->db_m);
    if (!core_->db.Read(core_->Now(), &list)) return false;
  }
  out = StationSnapshot();
  out.stations = std::move(list);
  out.origin = StationOrigin::Runtime;
  out.held = false;
  out.settled = true;
  out.epoch = 0;
  out.room.clear();
  return true;
}

void MonadoHost::Apply(const Transform &x, bool hide_unplaced) {
  (void)hide_unplaced;
  core_->Apply(x);
}

std::vector<std::string> MonadoHost::Warnings() {
  std::lock_guard<std::mutex> g(core_->m);
  return core_->warnings;
}

HostStats MonadoHost::Stats() {
  HostStats s;
  s.section = "origin";
  bool running;
  size_t origins;
  {
    std::lock_guard<std::mutex> g(core_->m);
    running = core_->session_running;
    origins = core_->lh_origins.size();
  }
  s.flags.push_back({"session", running});
  s.numbers.push_back({"poses_per_s", core_->poses_per_s.load()});
  s.numbers.push_back({"offset_writes", (double)core_->writes.load()});
  s.numbers.push_back({"origins", (double)origins});
  return s;
}

void MonadoHost::StartApp() {
  Core &c = *core_;
  if (!c.opt.has_display || !c.opt.has_display()) {
    c.Emit("monado.app_start", {FStr("result", "no_display")});
    return;
  }
  if (c.opt.app_path.empty() || !FileExists(c.opt.app_path)) {
    c.Emit("monado.app_start", {FStr("result", "missing"), FStr("path", platform::LogPath(c.opt.app_path))});
    return;
  }
  std::string err;
  if (!platform::StartDetached(c.opt.app_path, {}, "", nullptr, &err))
    c.Emit("monado.app_start", {FStr("result", "failed"), FStr("error", err)});
}

}  // namespace monado
}  // namespace lhsync
