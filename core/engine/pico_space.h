#pragma once
#include <algorithm>
#include "core/engine/transform.h"

namespace lhsync {

// Keep a single raw Lighthouse -> PICO transform. Compare it at a fixed
// point in the room so a head turn cannot change the gain or pivot.
struct PicoSpace {
  Transform shown, candidate, target;
  V3 pivot;
  double last_tick = -1, last_fit = -1;
  int count = 0;

  V3 At(const Transform &x) const { return ToM3(x.q)*pivot+x.t; }
  bool Near(const Transform &a,const Transform &b,double m,double deg) const {
    return norm(At(a)-At(b))<=m && QuatDeg(a.q,b.q)<=deg;
  }
  bool Observe(const Transform &fit, double step, bool reliable) {
    if (step==last_fit) return false;
    if (step-last_fit>2.5) count=0;
    last_fit=step;
    if (!reliable) {
      count=0;
      target=shown;
      return false;
    }
    if (Near(fit,shown,.006,.15)) {
      count=0;
      target=shown;
      return false;
    }
    if (!count || !Near(fit,candidate,.015,.35)) {
      candidate=fit;
      target=shown;
      count=1;
      return false;
    }
    count=std::min(count+1,4);
    const double f=1.0/count;
    V3 at=At(candidate)*(1-f)+At(fit)*f;
    candidate.q=Slerp(candidate.q,fit.q,f);
    candidate.t=at-ToM3(candidate.q)*pivot;
    if (count<3) return false;
    target=candidate;
    return count==3;
  }
  Transform Advance(double now) {
    const double dt=std::clamp(now-last_tick,0.,.1);
    last_tick=now;
    V3 delta=At(target)-At(shown);
    const double distance=norm(delta), angle=QuatDeg(shown.q,target.q);
    const bool far=distance>.05 || angle>1.5;
    const double f=std::min({1.,dt*(far?.015:.003)/std::max(1e-10,distance),
                                 dt*(far?.3:.06)/std::max(1e-10,angle)});
    const V3 at=At(shown)+delta*f;
    shown.q=Slerp(shown.q,target.q,f);
    shown.t=at-ToM3(shown.q)*pivot;
    return shown;
  }
};

}  // namespace lhsync
