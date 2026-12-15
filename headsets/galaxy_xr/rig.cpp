// Rig parser of the Galaxy XR: the camera calibration its device part sends.
#include <string>

#include "core/rig/camera_list.h"
#include "core/rig/registry.h"
#include "core/rig/rig.h"
#include "core/util/json.h"

namespace {

using lhsync::CameraRig;
using lhsync::JVal;
using lhsync::RigTraits;

bool KindIs(const JVal &payload, const char *k) {
  const JVal *kind = payload.get("kind");
  return kind && kind->t == JVal::Str && kind->s == k;
}

bool Accepts(const JVal &payload) { return KindIs(payload, "galaxy_xr") || KindIs(payload, "galaxy_xr_sensor"); }

bool Parse(const JVal &root, CameraRig &rig, RigTraits &traits, std::string *error) {
  if (!Accepts(root)) {
    if (error) *error = "kind is not galaxy_xr or galaxy_xr_sensor";
    return false;
  }
  const JVal *cams = root.get("GxrCameraCalibration");
  if (!cams || cams->t != JVal::Arr) {
    if (error) *error = "no GxrCameraCalibration list";
    return false;
  }
  if (!lhsync::ParseCameraList(*cams, rig, error)) return false;
  rig.model = "Galaxy XR";
  traits = RigTraits();
  traits.exact_time = KindIs(root, "galaxy_xr_sensor");
  return true;
}

}  // namespace

extern const lhsync::RigParser kRig_galaxy_xr = {"galaxy_xr", Accepts, Parse};
