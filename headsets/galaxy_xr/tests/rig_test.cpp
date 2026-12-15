// Rig parser of this headset module: its payload fixture.
#include <string>

#include "tests/unit/core_rig/rig_checks.h"

using namespace lhsync;
using namespace lhsync::rig_checks;

TEST_CASE("galaxy_xr payload") {
  CameraRig rig;
  RigTraits traits;
  std::string err, id;
  REQUIRE_MESSAGE(ParseRig(Fixture("galaxy_xr"), rig, traits, &err, &id), err);
  CHECK(id == "galaxy_xr");
  CHECK(rig.Count() == 2);
  CHECK(rig.cams[0].lens.model == LensModel::PinholeXY);
  CHECK(rig.cams[0].lens.fx == 301.2);
  CHECK(rig.cams[0].lens.fy == 299.8);
  CHECK(rig.cams[0].lens.cx == 401.5);
  CHECK(rig.cams[0].ir_scale == 1.0);
  CHECK(traits.exact_time);
  CHECK(traits.grid_periods_s.empty());
  CheckLhsyncRoundTrip(rig, traits);
}

