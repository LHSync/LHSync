// Fakes of the SteamVR host's runtime interfaces for the unit tests.
#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "hosts/steamvr/devices.h"
#include "hosts/steamvr/steamvr_host.h"
#include "hosts/steamvr/openvr_sdk.h"

namespace lhsync {
namespace test {

using PoseFn = void (*)(void *self, uint32_t device, const vr::DriverPose_t &pose, uint32_t size);

// Device properties by index.
struct FakeDevice {
  std::map<int, std::string> strings;  // vr::ETrackedDeviceProperty -> value
  std::map<int, int32_t> ints;
};

class FakeProps : public DeviceProps {
 public:
  std::map<uint32_t, FakeDevice> devices;

  bool Exists(uint32_t index) override { return devices.count(index) != 0; }
  std::string String(uint32_t index, vr::ETrackedDeviceProperty prop) override {
    auto d = devices.find(index);
    if (d == devices.end()) return "";
    auto s = d->second.strings.find((int)prop);
    return s == d->second.strings.end() ? "" : s->second;
  }
  bool Int32(uint32_t index, vr::ETrackedDeviceProperty prop, int32_t *out) override {
    auto d = devices.find(index);
    if (d == devices.end()) return false;
    auto s = d->second.ints.find((int)prop);
    if (s == d->second.ints.end()) return false;
    *out = s->second;
    return true;
  }

  void Add(uint32_t index, const std::string &system, int32_t device_class, const std::string &serial,
           const std::string &model = "", const std::string &mode_label = "") {
    FakeDevice d;
    d.strings[vr::Prop_TrackingSystemName_String] = system;
    d.strings[vr::Prop_SerialNumber_String] = serial;
    d.strings[vr::Prop_ModelNumber_String] = model;
    if (!mode_label.empty()) d.strings[vr::Prop_ModeLabel_String] = mode_label;
    d.ints[vr::Prop_DeviceClass_Int32] = device_class;
    devices[index] = d;
  }
};

// An object whose vtable slot 1 is a test function: the layout of IVRServerDriverHost_006 for the tap.
struct FakeDriverHost {
  void **vtable;
};

class FakeRuntime : public SteamVrRuntime {
 public:
  double now = 1000;
  void *driver_host = nullptr;
  std::vector<vr::TrackedDevicePose_t> raw;  // empty: RawPoses false
  bool change_setting = false;
  bool space_calibrator = false;

  void *ServerDriverHost() override { return driver_host; }
  bool RawPoses(vr::TrackedDevicePose_t *out, uint32_t count) override {
    if (raw.empty()) return false;
    for (uint32_t i = 0; i < count; i++) out[i] = i < raw.size() ? raw[i] : vr::TrackedDevicePose_t{};
    return true;
  }
  double Now() override { return now; }
  bool EnableMultipleDrivers() override { return change_setting; }
  bool ModuleLoaded(const char *file_name) override {
    return space_calibrator && std::string(file_name) == SteamVrHost::kSpaceCalibratorModule;
  }
};

struct HeadCall {
  double t;
  Quat q;
  V3 p;
};
struct DeviceCall {
  int device;
  double t;
  V3 p;
  Quat q;
};

class FakePoseSink : public HostPoseSink {
 public:
  std::vector<HeadCall> head;
  std::vector<DeviceCall> device;
  void OnHeadPose(double t, const Quat &q, V3 p) override { head.push_back({t, q, p}); }
  void OnDevicePose(int d, double t, V3 p, const Quat &q) override { device.push_back({d, t, p, q}); }
};

class RecordingEvents : public EventSink {
 public:
  std::vector<std::string> lines;
  void OnEvent(const Event &e) override { lines.push_back(FormatEvent(e)); }
};

inline vr::DriverPose_t MakePose() {
  vr::DriverPose_t p{};
  p.poseIsValid = true;
  p.deviceIsConnected = true;
  p.result = vr::TrackingResult_Running_OK;
  p.qRotation = {1, 0, 0, 0};
  p.qWorldFromDriverRotation = {1, 0, 0, 0};
  p.qDriverFromHeadRotation = {1, 0, 0, 0};
  return p;
}

}  // namespace test
}  // namespace lhsync
