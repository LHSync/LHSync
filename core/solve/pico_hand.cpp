#include "core/solve/pico_hand.h"
#include <algorithm>
#include <cmath>
#include "core/math/linalg.h"
#include "core/room/reference_frame.h"

namespace lhsync::hand {
namespace {
struct Pair { V3 c,b; M3 C,B; };
using Pairs=std::vector<Pair>;

double P90(std::vector<double> v) {
  auto at=v.begin()+v.size()*9/10;
  std::nth_element(v.begin(),at,v.end());
  return *at;
}

// Split before fitting or selecting a delay. Exclude both edges of
// each validation block so no interpolated tracker sample is reused.
void Match(const Stream &right,const Stream &tracker,double lag,Pairs &train,Pairs &test) {
  size_t j=1;
  double next=right.front().time;
  for (const auto &c:right) {
    if (c.time<next) continue;
    next=c.time+.026;
    double phase=std::fmod(c.time,2.);
    if (phase<.07 || std::abs(phase-.54)<.07 || phase>1.93) continue;
    const double t=c.time+lag;
    while (j<tracker.size() && tracker[j].time<t) ++j;
    if (j==tracker.size()) break;
    const auto &a=tracker[j-1], &b=tracker[j];
    double dt=b.time-a.time;
    if (t<a.time || dt>.040 || dt<=0) continue;
    double f=(t-a.time)/dt;
    (phase<.54?test:train).push_back({c.p,a.p+(b.p-a.p)*f,ToM3(c.q),ToM3(Slerp(a.q,b.q,f))});
  }
}

// The constant mount orientation cancels in a relative rotation. In
// rotation-vector form the two changes differ by the room rotation R.
bool Seed(const Pairs &p,M3 &R) {
  std::vector<V3> a,b;
  for (size_t i=16;i<p.size();i+=std::max<size_t>(1,p.size()/40)) {
    V3 u=RotVec(p[i].B*T(p[i-16].B)), v=RotVec(p[i].C*T(p[i-16].C));
    if (norm(v)<.12 || norm(v)>2.8 || std::abs(norm(u)-norm(v))>.13) continue;
    for (double s:{-4.,4.}) { a.push_back(u*s); b.push_back(v*s); }
  }
  if (a.size()<10) return false;
  V3 x,y;
  FitTurn(a,b,std::vector<char>(a.size(),1),M3{},R,x,y);
  return true;
}

// R*b + t = c + C*m. Eliminate translation by weighted centering of
// residuals and Jacobians, then solve for rotation and the unknown lever arm.
bool Refine(const Pairs &p,M3 &R,Fit &out) {
  V3 origin,center,m;
  const double inv=1./p.size();
  for (const auto &v:p) { origin+=v.b*inv; center+=v.c*inv; }
  double span=0;
  for (const auto &v:p) span+=dot(v.c-center,v.c-center)*inv;
  if (span<.013) return false;
  for (int iter=0;iter<8;++iter) {
    double A[6][6]={}, rhs[6]={}, d[6]={}, sum=0;
    V3 avg[6]={}, mean;
    for (const auto &v:p) {
      V3 z=R*(v.b-origin);
      V3 e=v.c+v.C*m-z-center;
      const double w=iter==0?1.:std::min(1.,.018/std::max(1e-9,norm(e)));
      V3 J[6]={{0,-z.z,z.y},{z.z,0,-z.x},{-z.y,z.x,0},
               v.C.col(0)*-1,v.C.col(1)*-1,v.C.col(2)*-1};
      sum+=w;
      mean+=e*w;
      for (int i=0;i<6;++i) {
        avg[i]+=J[i]*w;
        rhs[i]+=w*dot(J[i],e);
        for (int j=0;j<6;++j) A[i][j]+=w*dot(J[i],J[j]);
      }
    }
    for (int i=0;i<6;++i) {
      rhs[i]-=dot(avg[i],mean)/sum;
      for (int j=0;j<6;++j) A[i][j]-=dot(avg[i],avg[j])/sum;
    }
    if ((iter==0 && MinEig(A,6)<.0025*sum) || !Solve(A,rhs,d,6)) return false;
    V3 dw{d[0],d[1],d[2]};
    if (!(norm(dw)<.35)) return false;
    for (int i=0;i<6;++i) mean=mean-avg[i]*d[i];
    center+=mean*(1./sum);
    m+=V3{d[3],d[4],d[5]};
    R=FromRotVec(dw)*R;
  }
  if (!(norm(m)<.33 && norm(m)>.015)) return false;
  out.pivot=origin;
  out.mount=m;
  out.x={true,ToQuat(R),center-R*origin};
  return true;
}

double Score(const Pairs &p,const M3 &mount,Fit &f) {
  std::vector<double> errors,angles;
  const M3 R=ToM3(f.x.q);
  for (const auto &v:p) {
    errors.push_back(norm(R*v.b+f.x.t-v.c-v.C*f.mount));
    angles.push_back(RotDeg(T(v.C)*R*v.B*T(mount)));
  }
  f.median=Median(errors);
  f.p90=P90(errors);
  f.angle90=P90(angles);
  return f.median+.35*f.p90+.002*Median(angles);
}

M3 Mount(const Pairs &p,const M3 &R) {
  // Coordinate medians of local orientation deviations around a common reference.
  auto relative=[&](const Pair &v){return T(v.C)*R*v.B;};
  M3 base=relative(p[p.size()/2]);
  std::vector<double> axis[3];
  for (const auto &v:p) {
    V3 w=RotVec(relative(v)*T(base));
    for (int i=0;i<3;++i) axis[i].push_back(w[i]);
  }
  return FromRotVec({Median(axis[0]),Median(axis[1]),Median(axis[2])})*base;
}
}  // namespace

Fit Estimate(const Stream &right,const Stream &tracker,int device) {
  if (right.size()<150 || tracker.size()<150 || right.back().time-right.front().time<5.) return {};
  Fit best;
  Pairs validation;
  M3 mount;
  for (int ms=-20;ms<=80;ms+=10) {
    Pairs train,test;
    Fit f;
    f.lag=ms*.001;
    Match(right,tracker,f.lag,train,test);
    if (train.size()<90 || test.size()<24) continue;
    M3 R;
    if (!Seed(train,R) || !Refine(train,R,f)) continue;
    M3 attachment=Mount(train,R);
    f.score=Score(train,attachment,f);
    if (f.score>=best.score || f.angle90>10 || f.median>.026 || f.p90>.052) continue;
    best=f;
    mount=attachment;
    validation=std::move(test);
  }
  if (validation.empty()) return {};
  Score(validation,mount,best);
  if (!(best.median<.026 && best.p90<.052 && best.angle90<10)) return {};
  best.device=device;
  best.samples=(int)validation.size();
  return best;
}
}  // namespace lhsync::hand
