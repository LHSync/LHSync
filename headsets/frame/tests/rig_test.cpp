// Rig parser of this headset module: its payload fixture.
#include <string>

#include "tests/unit/core_rig/rig_checks.h"

using namespace lhsync;
using namespace lhsync::rig_checks;

TEST_CASE("frame payload") {
  CameraRig rig;
  RigTraits traits;
  std::string err, id;
  REQUIRE_MESSAGE(ParseRig(Fixture("frame"), rig, traits, &err, &id), err);
  CHECK(id == "frame");
  CHECK(rig.Count() == 4);
  CHECK(rig.Used(0));
  CHECK(rig.Used(1));
  CHECK(!rig.Used(2));
  CHECK(!rig.Used(3));
  CHECK(rig.Unused() == "2, 3");
  CHECK(rig.cams[0].lens.model == LensModel::Kb4);
  CHECK(rig.cams[1].t.x == doctest::Approx(0.045));  // 90 mm from camera 0, which sits 45 mm left of the head
  CHECK(traits.exact_time);
  CHECK(traits.dim_dots);
  CHECK(traits.grid_periods_s.empty());
  CheckLhsyncRoundTrip(rig, traits);
}

