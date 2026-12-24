#pragma once
#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

namespace lhsync {

// All times in PC seconds. Sensor timestamps are mapped by the same link clock
// as the PXR frames. Unsigned speeds avoid assuming an Android sensor mounting.
class PicoGyro {
  struct Sample { double t, w; };
  std::deque<Sample> samples_;
  double next_ = 0, reference_ = 0, correction_ = 0, confident_ = -1e9;
  bool anchored_ = false;
 public:
  double lead = 0, error = 0;
  bool valid = false;
  int accepted = 0;
  void AnchorOptics() {
    // The next optical timing estimate includes the streamer's prediction.
    // Only compensate subsequent changes, never add the full lead.
    anchored_ = valid;
    reference_ = lead;
    correction_ = 0;
  }
  bool Add(double t, double w) {
    if (!std::isfinite(t) || !std::isfinite(w) || w < 0 || w > 2000) return false;
    if (!samples_.empty()) {
      double gap = t-samples_.back().t;
      if (gap <= 0) return false;
      if (gap > .1) *this = {};
    }
    if (samples_.empty()) next_ = t+3.3;
    samples_.push_back({t,w});
    ++accepted;
    while (samples_.size()>1200 || samples_.front().t < t-4) samples_.pop_front();
    return true;
  }
  bool Speed(double t, double &w) const {
    auto i = std::lower_bound(samples_.begin(),samples_.end(),t,
        [](const Sample &s,double at){return s.t<at;});
    if (i==samples_.end()) {
      if (samples_.empty() || t-samples_.back().t>.012) return false;
      w=samples_.back().w;
    } else if (i==samples_.begin()) {
      if (i->t-t>.006) return false;
      w=i->w;
    } else {
      auto a=i-1;
      if (i->t-a->t>.016) return false;
      w=a->w+(i->w-a->w)*(t-a->t)/(i->t-a->t);
    }
    return true;
  }
  double Correction(double t) const {
    return valid && t-confident_<1.6 && !samples_.empty() && t-samples_.back().t<.025 ? correction_ : 0.;
  }

  // Match centered 50 ms windows over three seconds at most once per second.
  // Lead > 0 means the earlier HMD pose matches the physical motion.
  template<class History> bool Estimate(double now,const History &poses) {
    if (samples_.empty() || now<next_) return false;
    next_=now+1;
    valid=false;
    const double t0=now-3.2;
    constexpr int n=600, lo=-4, hi=16;
    constexpr double dt=.005;
    double h[n+hi-lo]={};
    for (int j=0;j<n+hi-lo;++j) {
      double w;
      h[j]=poses.Speed(t0+(j-hi)*dt+.025,w,.050) && std::isfinite(w) ? w : -1;
    }
    double sums[hi-lo+1]={};
    int used=0;
    double sum=0,sq=0;
    for (int j=0;j<n;j+=2) {
      bool good=true;
      double x=0;
      for (int k=-5;k<=5;++k) {
        double w;
        if (!Speed(t0+(j+k)*dt,w)) {good=false;break;}
        x+=w*((k==-5 || k==5)?.05:.1);
      }
      if (!good || x>220) continue;
      for(int l=lo;l<=hi;++l) if(h[j+hi-l]<0) good=false;
      if (!good) continue;
      ++used;sum+=x;sq+=x*x;
      for (int l=lo;l<=hi;++l)
        sums[l-lo]+=std::min(35.,std::fabs(x-h[j+hi-l]));
    }
    if (used>=255 && sq/used-(sum/used)*(sum/used)>100) {
      int k=int(std::min_element(sums,sums+hi-lo+1)-sums);
      error=sums[k]/used;
      if (k>=2 && k<=hi-lo-2 && error<8 &&
          std::min(sums[k-2],sums[k+2])-sums[k]>.12*used) {
        valid=true;
        lead=(lo+k)*dt;
        confident_=now;
        if (!anchored_) AnchorOptics();
        double target=std::clamp(lead-reference_,-.006,.006);
        correction_+=std::clamp(.3*(target-correction_),-.001,.001);
      }
    }
    if (!valid) {
      correction_=0;
      if (now-confident_>4) anchored_=false;
    }
    return true;
  }
};
}  // namespace lhsync
