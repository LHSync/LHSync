// SteamVrHost: the Host of the SteamVR driver.
#pragma once
#include "hosts/steamvr/pico_geometry.h"
#include "core/solve/pico_hand.h"
#include <map>
#include <deque>
#include <atomic>
#include <memory>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "core/util/event.h"
#include "hosts/steamvr/app_launcher.h"
#include "hosts/steamvr/devices.h"
#include "hosts/steamvr/input_tap.h"
#include "hosts/steamvr/pose_tap.h"
#include "hosts/steamvr/steamvr_stations.h"
#include "hosts/steamvr/transform_slot.h"
#include "service/host.h"
#include "hosts/steamvr/openvr_sdk.h"

namespace lhsync {

// The runtime calls of the host. OpenVrRuntime makes the OpenVR ones; tests supply fakes.
class SteamVrRuntime {
 public:
  virtual ~SteamVrRuntime() = default;
  // The IVRServerDriverHost_006 object; nullptr when absent.
  virtual void *ServerDriverHost() = 0;
  // GetRawTrackedDevicePoses(0, out, count). false: no host interface.
  virtual bool RawPoses(vr::TrackedDevicePose_t *out, uint32_t count) = 0;
  // s, service clock (platform::MonotonicSeconds).
  virtual double Now() = 0;
  // Reads steamvr.activateMultipleDrivers; when it is false, sets it to true. true: the setting was changed.
  virtual bool EnableMultipleDrivers() = 0;
  // true when a module of this file name is loaded in the process.
  virtual bool ModuleLoaded(const char *file_name) = 0;
  // The IVRDriverInput objects the input tap reads: IVRDriverInput_005 and IVRDriverInput_004, those that exist, into
  // out. Returns their count; 0: *error holds why there is none (an IVRDriverInput_006 exists, or neither does).
  virtual int DriverInputs(void *out[InputTap::kMaxObjects], std::string *error) = 0;
};

class OpenVrRuntime : public SteamVrRuntime {
 public:
  void *ServerDriverHost() override;
  bool RawPoses(vr::TrackedDevicePose_t *out, uint32_t count) override;
  double Now() override;
  bool EnableMultipleDrivers() override;
  bool ModuleLoaded(const char *file_name) override;
  int DriverInputs(void *out[InputTap::kMaxObjects], std::string *error) override;
};

// The pose as OpenVR reports it in raw lighthouse space: WorldFromDriver * pose * DriverFromHead.
void RawPose(const vr::DriverPose_t &pose, V3 *p, Quat *q);
// Prepends x to the pose's WorldFromDriver: q' = x.q * q, t' = x.q * t + x.t.
void PrependTransform(const Transform &x, vr::DriverPose_t &pose);

class SteamVrHost : public Host, public PoseTap::Sink {
 public:
  // 20 s: a lighthouse controller or tracker is hidden at most this long after its first pose without a transform.
  static constexpr double kHideFor = 20;
  static constexpr const char *kSpaceCalibratorModule = "driver_01spacecalibrator.dll";
  // Trackpad click of a controller without a click component: down from a force of kPadDown on, up at a force of
  // kPadUp or less once kPadHoldS passed.
  static constexpr float kPadDown = 0.65f, kPadUp = 0.25f;
  static constexpr double kPadHoldS = 0.15;
  // s, a hand's controller stays the hand's while its newest tracked pose is younger than this.
  static constexpr double kHandKeepS = 1.0;

  // devices, runtime and events outlive the host. events may be nullptr.
  SteamVrHost(lhsync::Devices &devices, SteamVrRuntime &runtime, EventSink *events);
  ~SteamVrHost() override;

  // Driver Init: steamvr.activateMultipleDrivers (warning restart_steamvr when it was changed), Space Calibrator's
  // driver (warning space_calibrator_loaded).
  void Init();
  void LoadRoomProfile(const std::string &text);
  void SetPicoHeightProfile(bool enabled) { pico_height_profile_ = enabled; }

  // Host
  const char *name() const override { return "steamvr"; }
  const char *title() const override { return "SteamVR"; }
  HmdInfo Hmd() override;
  std::vector<HostDevice> Devices() override;
  bool Start(HostPoseSink *sink, std::string *error) override;
  void Stop() override;
  bool Stations(StationSnapshot &out) override;
  void Complete(StationSnapshot &s) override;
  void Apply(const Transform &x, bool hide_unplaced) override;
  bool SamplingRoom() const override { return sampling_.load(); }
  bool AutomaticRoom() const override { return automatic_.load(); }
  Transform RefineRoom(const Transform &x,bool enabled,bool paused) override;
  void ResetAnchor() override;
  std::vector<std::string> Warnings() override;
  HostStats Stats() override;
  void StartApp() override;
  // The input tap; a hand controller whose components were created before it has no inputs: warning relay_restart.
  bool SetInputCapture(bool on, std::string *error) override;
  void Hands(HostHand out[2]) override;

  // PoseTap::Sink: the rules in this order: 1.
  bool OnPose(uint32_t device, vr::DriverPose_t &pose) override;

  bool tap_installed() const { return tap_.installed(); }
  bool input_tap_installed() const { return capture_.load(std::memory_order_acquire); }

 private:
  void AddWarning(const std::string &code);
  // Index of the hand's controller among the lighthouse controllers that report the hand: the one chosen before while
  // its newest tracked pose is younger than kHandKeepS, else the one with the newest tracked pose; -1 when none reports
  // the hand.
  int HandDevice(int hand);
  void Emit(const char *code, std::vector<Field> fields = {});
  void CheckSpaceCalibrator();

  lhsync::Devices &devices_;
  SteamVrRuntime &runtime_;
  EventSink *events_;
  PoseTap tap_;
  InputTap input_;
  std::mutex input_m_;                 // SetInputCapture and Hands
  std::atomic<bool> capture_{false};   // the input tap is installed
  std::atomic<double> pose_at_[lhsync::Devices::kMax];  // s, newest tracked pose of a lighthouse device during capture
  std::atomic<int> hand_device_[2];    // HandDevice's last choice per hand; -1 none
  bool pad_down_[2] = {false, false};  // trackpad click from the force, per hand
  double pad_since_[2] = {0, 0};       // s, start of that click
  bool pico_height_profile_ = false;  // configured before Start
  struct RoomProfile {
    V3 center, slope[3], shift;
    bool rigid = false;
    bool zones = false;
    V3 bottom, up, band;
    Quat correction{};
    std::vector<V3> bases;
    struct Trim { std::string serial; V3 delta; };
    std::vector<Trim> lower;
    std::vector<std::string> ids, hands;
    int slot = 0;
  };
  using Room = std::shared_ptr<const RoomProfile>;
  std::vector<Room> rooms_;  // Only init and the Apply thread touch this list.
  Room current_;            // Snapshot shared with the pose callbacks.
  std::atomic<bool> sampling_{false};
  std::atomic<bool> automatic_{false};
  std::string mode_file_;
  std::string live_id_, live_result_, live_tick_;
  double live_until_ = -1;
  int original_slot_ = -1;
  bool Matches(const RoomProfile &room, const StationSnapshot &snapshot, bool retained);
  void LiveRequest(double now, const std::string &text, const StationSnapshot &snapshot, Room &best);
  std::string probe_;
  double next_probe_ = -1;
 public:
  void AddRoom(const std::string &text, int slot);
  void SetProbe(const std::string &path) { probe_ = path; }
  void SetModeFile(const std::string &path) { mode_file_=path; }
 private:
  TransformSlot slot_;
  SteamVrStations stations_;
  PicoGeometry geometry_;
  StationSnapshot filtered_;
  void AnchorPose(int index,double now,V3 p,Quat q);
  std::atomic<bool> anchor_collect_{false};
  std::mutex anchor_mutex_;
  std::map<int,std::deque<hand::Pose>> anchor_poses_;
  hand::Pose previous_head_{};
  std::atomic<bool> frame_jump_{false};
  double last_full_room_=-1;
  StationSnapshot anchor_room_;
  hand::Fit pending_, locked_;
  Transform shown_;
  double next_solve_=-1, next_report_=-1, last_step_=-1, last_fit_=-1;
  std::atomic<double> lead_{0}, residual_{-1};
  std::atomic<int> paired_{-1};
  std::atomic<bool> recent_{false};
  AppLauncher app_;
  std::atomic<HostPoseSink *> sink_{nullptr};
  std::atomic<double> first_unplaced_{-1};  // s, first hidden pose since the last active transform; -1: none
  std::atomic<uint64_t> hmd_poses_{0}, lighthouse_poses_{0}, moved_{0}, hidden_{0};
  std::mutex m_;
  std::vector<std::string> warnings_;
};

}  // namespace lhsync
