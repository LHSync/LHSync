#pragma once
#include <vector>
#include "core/engine/transform.h"

namespace lhsync::hand {

struct Pose { double time; V3 p; Quat q; };
using Stream = std::vector<Pose>;
struct Fit {
  Transform x;
  V3 pivot, mount;
  double lag=0, median=0, p90=0, angle90=0, score=1e9;
  int device=-1, samples=0;
};

// Inputs are unmodified poses in each driver's frame. The tracker can
// report later than the hand. Times are on the same monotonic clock.
Fit Estimate(const Stream &right, const Stream &tracker, int device);

}  // namespace lhsync::hand
