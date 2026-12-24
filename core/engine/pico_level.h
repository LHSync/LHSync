#pragma once
#include <algorithm>
#include "core/engine/constants.h"
#include "core/math/mat.h"

namespace lhsync {

// For an already aligned PICO room only. The first fit after acquisition
// must still be able to establish the actual camera level in one pass.
struct PicoLevelGuard {
  double hold_until = -1;
  double pending_since = -1;
  M3 pending;

  void Capture(double now) {
    hold_until = now + 30.0;
    pending_since = -1;
  }
  bool Holding(double now) const { return now < hold_until; }

  // Consecutive solves overlap heavily. Require the same direction and
  // magnitude for at least 30 s before accepting a large change.
  bool Confirm(const M3 &tilt, double now) {
    if (Holding(now)) return false;
    if (RotDeg(tilt) > kLevelJump) {
      if (pending_since < 0 || now - pending_since > 75.0 ||
          RotDeg(tilt * T(pending)) > 0.20) {
        pending = tilt;
        pending_since = now;
        return false;
      }
      if (now - pending_since < 30.0) return false;
    }
    pending_since = -1;
    return true;
  }

  static double Share(double degrees, double nominal) {
    return degrees > 0 ? std::min(nominal, 0.10 / degrees) : nominal;
  }

  // One stable multi-camera estimate on held-out frames can move faster.
  // Keep the conservative path for weak improvements.
  static double JointShare(double angle,double gain,double worst,double nominal) {
    if(angle<=0)return nominal;
    if(gain<.03 || worst>.60)return Share(angle,nominal);
    return std::min(.8,(gain>=.15 ? 1.25 : .45)/angle);
  }
};

}  // namespace lhsync
