#include "hosts/steamvr/devices.h"

#include <cctype>

namespace lhsync {

namespace {
const char kLighthouse[] = "lighthouse";
}

bool OpenVrDeviceProps::Exists(uint32_t index) {
  auto *p = vr::VRProperties();
  return p && p->TrackedDeviceToPropertyContainer(index) != vr::k_ulInvalidPropertyContainer;
}

std::string OpenVrDeviceProps::String(uint32_t index, vr::ETrackedDeviceProperty prop) {
  auto *p = vr::VRProperties();
  if (!p) return "";
  auto c = p->TrackedDeviceToPropertyContainer(index);
  if (c == vr::k_ulInvalidPropertyContainer) return "";
  char buf[256] = "";
  vr::ETrackedPropertyError e = vr::TrackedProp_Success;
  p->GetStringProperty(c, prop, buf, sizeof buf, &e);
  return e == vr::TrackedProp_Success ? std::string(buf) : std::string();
}

bool OpenVrDeviceProps::Int32(uint32_t index, vr::ETrackedDeviceProperty prop, int32_t *out) {
  auto *p = vr::VRProperties();
  if (!p) return false;
  auto c = p->TrackedDeviceToPropertyContainer(index);
  if (c == vr::k_ulInvalidPropertyContainer) return false;
  vr::ETrackedPropertyError e = vr::TrackedProp_Success;
  int32_t v = p->GetInt32Property(c, prop, &e);
  if (e != vr::TrackedProp_Success) return false;
  *out = v;
  return true;
}

Generation StationGeneration(const std::string &model_number) {
  return model_number.find("V2-X") != std::string::npos ? Generation::V1 : Generation::V2;
}

int StationChannel(const std::string &mode_label) {
  if (mode_label.empty() || mode_label.size() > 2) return 0;
  int ch = 0;
  for (char c : mode_label) {
    if (!std::isdigit((unsigned char)c)) return 0;
    ch = ch * 10 + (c - '0');
  }
  return ch >= 1 && ch <= 16 ? ch : 0;
}

void Devices::Frame() {
  if (frame_++ % kScanEvery == 0) Scan();
}

void Devices::Scan() {
  for (uint32_t i = 0; i < kMax; i++) {
    DeviceKind k = kind(i);
    if (k == DeviceKind::Unknown) {
      Classify(i);
      k = kind(i);
    }
    if (k == DeviceKind::Station) ReadStation(i);
    else if (k == DeviceKind::Tracked) ReadReceiver(i);
  }
}

void Devices::Classify(uint32_t i) {
  if (!props_.Exists(i)) return;
  std::string sys = props_.String(i, vr::Prop_TrackingSystemName_String);
  if (sys.empty()) return;
  DeviceInfo &d = info_[i];
  d.tracking_system = sys;
  d.serial = props_.String(i, vr::Prop_SerialNumber_String);
  d.model = props_.String(i, vr::Prop_ModelNumber_String);
  d.manufacturer = props_.String(i, vr::Prop_ManufacturerName_String);
  d.actual_system = props_.String(i, vr::Prop_ActualTrackingSystemName_String);
  int32_t cls = vr::TrackedDeviceClass_Invalid;
  props_.Int32(i, vr::Prop_DeviceClass_Int32, &cls);
  d.device_class = cls;

  DeviceKind k = DeviceKind::Other;
  if (cls == vr::TrackedDeviceClass_HMD) {
    k = hmd_.load() < 0 ? DeviceKind::Hmd : DeviceKind::Other;
  } else if (sys == kLighthouse) {
    k = cls == vr::TrackedDeviceClass_TrackingReference ? DeviceKind::Station : DeviceKind::Tracked;
  }
  if (k == DeviceKind::Station) generation_[i].store((int)StationGeneration(d.model), std::memory_order_relaxed);
  kind_[i].store((int)k, std::memory_order_release);
  if (k == DeviceKind::Hmd) hmd_.store((int)i, std::memory_order_release);
}

void Devices::ReadStation(uint32_t i) {
  Generation g = generation(i);
  int ch = g == Generation::V2 ? StationChannel(props_.String(i, vr::Prop_ModeLabel_String)) : 0;
  channel_[i].store(ch, std::memory_order_relaxed);
}

void Devices::ReadReceiver(uint32_t i) {
  std::string r = props_.String(i, vr::Prop_ConnectedWirelessDongle_String);
  std::lock_guard<std::mutex> g(receiver_m_);
  receiver_[i] = r;
}

std::string Devices::receiver(uint32_t index) const {
  if (index >= kMax) return "";
  std::lock_guard<std::mutex> g(receiver_m_);
  return receiver_[index];
}

HmdInfo Devices::Hmd() const {
  HmdInfo h;
  int i = hmd_index();
  if (i < 0) return h;
  const DeviceInfo &d = info_[i];
  h.present = true;
  h.lighthouse_tracked = d.tracking_system == kLighthouse;
  h.model = d.model;
  if (!d.manufacturer.empty()) h.model += (h.model.empty() ? "" : " ") + d.manufacturer;
  h.serial = d.serial;
  h.streamer = d.actual_system.empty() ? d.tracking_system : d.actual_system;
  return h;
}

std::vector<HostDevice> Devices::Tracked() const {
  std::vector<HostDevice> out;
  for (uint32_t i = 0; i < kMax; i++) {
    if (kind(i) != DeviceKind::Tracked) continue;
    HostDevice d;
    d.id = (int)i;
    d.serial = info_[i].serial;
    d.receiver = receiver(i);
    out.push_back(d);
  }
  return out;
}

}  // namespace lhsync
