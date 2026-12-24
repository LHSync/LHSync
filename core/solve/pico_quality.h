#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include "core/math/vec.h"
#include "core/solve/constants.h"
#include "core/solve/rays.h"

namespace lhsync {

struct PicoErrors {
  int count=0, rejected=0;
  double median=-1, p90=-1;
  void Measure(std::vector<double> &v) {
    count=(int)v.size();
    if (!count) return;
    std::sort(v.begin(),v.end());
    median=.5*(v[count/2]+v[(count-1)/2]);
    p90=v[(9*count-1)/10];
    rejected=(int)(v.end()-std::lower_bound(v.begin(),v.end(),INLIER));
  }
};

struct PicoQuality {
  PicoErrors total;
  std::array<PicoErrors,4> cameras{};
  std::array<PicoErrors,3> bases{};
  int rays=0;
  // Measure plausible candidates before the inlier gate. Luminous objects
  // outside the search cone are not treated as identified stations.
  static PicoQuality Evaluate(const Rays &r,const std::vector<V3> &points) {
    PicoQuality q;
    if (points.size()!=3) return q;
    std::vector<double> all,cam[4],base[3];
    for(size_t n=0;n<r.size();++n) {
      int id=r.C[n];
      if (id<0 || id>=4) continue;
      ++q.rays;
      int k=-1;
      double best=std::cos(5./kDeg);
      for(int j=0;j<3;++j) {
        V3 v=points[j]-r.O[n];
        double d=norm(v);
        if (d<.1) continue;
        double c=dot(v,r.D[n])/d;
        if(c>best){best=c;k=j;}
      }
      if(k<0)continue;
      double a=kDeg*std::acos(std::min(1.,best));
      all.push_back(a);cam[id].push_back(a);base[k].push_back(a);
    }
    q.total.Measure(all);
    for(int c=0;c<4;++c)q.cameras[c].Measure(cam[c]);
    for(int k=0;k<3;++k)q.bases[k].Measure(base[k]);
    return q;
  }
};

// Split by time blocks so all cameras from an exposure stay on one side.
// The split remains stable as the sliding window advances.
inline void PicoSplit(const Rays &r,Rays &train,Rays &check) {
  for(size_t n=0;n<r.size();++n) {
    double stamp=std::isfinite(r.G[n]) ? r.G[n] : r.T[n];
    Rays &d=((long long)std::floor(stamp*4)%4==0)?check:train;
    d.T.push_back(r.T[n]);d.G.push_back(r.G[n]);
    d.O.push_back(r.O[n]);d.D.push_back(r.D[n]);d.C.push_back(r.C[n]);
    d.B.push_back(r.B[n]);d.A.push_back(r.A[n]);
  }
}

// Compare the same validation rays, including displaced dim dots. A candidate
// cannot improve its score by dropping a difficult camera or station.
struct PicoValidation {
  double before=0,after=0,worst=0;
  int cameras=0, samples=0;
  bool Check(const Rays &r,const std::vector<V3> &old,const std::vector<V3> &fit) {
    if(old.size()!=3 || fit.size()!=3)return false;
    *this={};
    std::vector<double> a[7],b[7];
    for(size_t n=0;n<r.size();++n){
      int c=r.C[n];
      if(c<0 || c>=4)continue;
      int k=-1;
      double best=5, prior=0, next=0;
      for(int j=0;j<3;++j) {
        auto error=[&](V3 p){
          V3 v=p-r.O[n];
          double d=norm(v);
          return d<.1 ? 180. : std::acos(std::clamp(dot(v,r.D[n])/d,-1.,1.))*kDeg;
        };
        double x=error(old[j]),y=error(fit[j]);
        if(std::min(x,y)<best){best=std::min(x,y);prior=x;next=y;k=j;}
      }
      if(k<0)continue;
      ++samples;
      for(int i:{k,3+c}){a[i].push_back(prior);b[i].push_back(next);}
    }
    for(int i=0;i<7;++i) {
      if(b[i].size()<6){if(i<3)return false;continue;}
      PicoErrors x,y;
      x.Measure(a[i]);y.Measure(b[i]);
      if(i<3){
        if(y.median>.75 || y.median>x.median+.18 || y.count-y.rejected<3)return false;
        before+=x.median/3;
        after+=y.median/3;
        worst=std::max(worst,y.median);
      }else{
        if(y.median>x.median+.25)return false;
        if(y.median<.8)++cameras;
      }
    }
    return cameras>=2 && after<=.50 && after<=before+.035;
  }
};

}  // namespace lhsync
