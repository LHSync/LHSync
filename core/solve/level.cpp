// The camera level: a tilt of the reference frame fitted from the sightings.
#include "core/solve/solver.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <unordered_map>

#include "core/math/linalg.h"
#include "core/solve/body.h"
#include "core/solve/constants.h"
#include "core/solve/identity.h"
#include "core/solve/rays.h"

namespace lhsync {

// The 4-DOF fit with the stations also tilted about pivot, on the same sightings.
bool Solver::Level(V3 pivot, LevelR &out, bool confirm_pico) {
  if (!has_x_) return false;
  if (LevelFrom(pivot, out, confirm_pico, x_)) return true;
  if (!confirm_pico) return false;

  // A strong pair can put the initial yaw in the wrong basin. Start the
  // six-parameter fit from a few distinct candidates with wider support.
  std::vector<std::string> keys;
  std::vector<V3> stations, axes;
  Stations(keys, stations, axes);
  if (stations.size() < 3 || stations.size() > 4) return false;
  Rays rays = Thin(GetRays(std::max(seen_ - 150.0, since_)));
  if (rays.size() < 60) return false;
  std::vector<X4> hypotheses;
  Hypotheses(rays, stations, hypotheses, 450);
  std::vector<int> sample;
  for (size_t n = 0, stride = std::max<size_t>(1, (rays.size() + 299) / 300); n < rays.size(); n += stride)
    sample.push_back((int)n);
  std::vector<int> support;
  BatchSupport(hypotheses, stations, axes, rays, sample, 5.0, support);
  std::vector<size_t> order(hypotheses.size());
  std::iota(order.begin(), order.end(), 0);
  auto score = [&](size_t i) {
    const int *c = &support[i * stations.size()];
    const int *end = c + stations.size();
    return (int)stations.size() * *std::min_element(c, end) +
           std::accumulate(c, end, 0) - *std::max_element(c, end);
  };
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return score(a) > score(b); });
  std::vector<X4> tried{x_};
  bool found = false;
  for (size_t i : order) {
    const X4 &h = hypotheses[i];
    if (std::any_of(tried.begin(), tried.end(), [&](const X4 &x) { return Apart(h, x, stations) < 0.25; }))
      continue;
    tried.push_back(h);
    LevelR fit;
    if (LevelFrom(pivot, fit, true, h) && (!found || (pico_joint_ ?
        fit.validation.after < out.validation.after : fit.med < out.med))) {
      out = fit;
      found = true;
    }
    if (tried.size() >= 5) break;
  }
  return found;
}

bool Solver::LevelFrom(V3 pivot, LevelR &out, bool confirm_pico, const X4 &seed) {
  std::vector<std::string> keys;
  std::vector<V3> S0, Z0;
  Stations(keys, S0, Z0);
  if ((int)S0.size() < LEVEL_STATIONS) return false;
  const double now = seen_;
  const bool joint=confirm_pico && pico_joint_ && S0.size()==3;
  const double window = joint ? 60.0 : confirm_pico ? 150.0 : WIN;
  const double dim_gate = confirm_pico ? 6.0 : DimGate();
  Rays r = GetRays(std::max(now - window, since_));
  Rays check;
  if(joint) {
    Rays train;
    PicoSplit(r,train,check);
    if(train.size()<60 || check.size()<18)return false;
    r=std::move(train);
  }
  X4 x = seed;
  M3 L;
  std::vector<V3> S(S0.size()), Z(Z0.size());
  auto level = [&] {
    for (size_t k = 0; k < S0.size(); k++) { S[k] = pivot + L * (S0[k] - pivot); Z[k] = L * Z0[k]; }
  };
  FitR f;
  // Above about 5 deg of tilt the 4-DOF fit holds two stations and misses the others by more than 6 deg. The first gate
  // takes those in.
  for (double gate : {16.0, 6.0, GATE, 0.6}) {
    level();
    f = Fit(x, S, Z, r, now, gate, nullptr, &pivot, dim_gate);
    if (!f.ok) return false;
    x = f.x;
    L = f.tilt * L;
  }
  if (!f.cond) return false;
  level();
  std::vector<int> cells;
  Support(x, S, Z, Thin(r), INLIER, cells);
  int held = 0;
  for (int c : cells) held += c >= LEVEL_CELLS;
  std::vector<V3> P, Zq;
  Predict(x, S, Z, P, Zq);
  std::vector<double> in;
  for (size_t n = 0; n < r.size(); n++) {
    int k; double a;
    Nearest(P, Zq, r.O[n], r.D[n], k, a);
    if (a < INLIER) in.push_back(a);
  }
  if (held < LEVEL_STATIONS || in.empty()) return false;
  if (confirm_pico && (held != (int)S.size() || S.size() > 4)) return false;
  double med = Median(in);
  if (med > LEVEL_MED) return false;
  if(joint) {
    std::vector<V3> old,oldZ;
    Predict(x_,S0,Z0,old,oldZ);
    if(!out.validation.Check(check,old,P))return false;
  }
  std::vector<V3> ts;  // the tilt step of each time slice, rotation vector (rad)
  double t0 = r.T.front(), t1 = r.T.back();
  for (int q = 0; q < LEVEL_SLICES; q++) {
    double a = t0 + (t1 - t0) * q / LEVEL_SLICES, b = t0 + (t1 - t0) * (q + 1) / LEVEL_SLICES;
    Rays s;
    for (size_t n = 0; n < r.size(); n++)
      if (r.T[n] >= a && (r.T[n] < b || q == LEVEL_SLICES - 1)) {
        s.T.push_back(r.T[n]); s.G.push_back(r.G[n]); s.O.push_back(r.O[n]); s.D.push_back(r.D[n]);
        s.C.push_back(r.C[n]); s.B.push_back(r.B[n]); s.A.push_back(r.A[n]);
      }
    if (s.size() < LEVEL_SLICE_RAYS) continue;
    if (confirm_pico) {
      std::vector<int> support;
      Support(x, S, Z, Thin(s), INLIER, support);
      if (std::count_if(support.begin(), support.end(), [](int n) { return n >= LEVEL_CELLS; }) < 2)
        continue;
    }
    FitR g = Fit(x, S, Z, s, now, 0.6, nullptr, &pivot, dim_gate);
    if (!g.ok) continue;
    const M3 &R = g.tilt;
    ts.push_back(V3{R.m[2][1] - R.m[1][2], R.m[0][2] - R.m[2][0], R.m[1][0] - R.m[0][1]} * 0.5);
  }
  if ((int)ts.size() < LEVEL_SLICES_MIN) return false;
  V3 m{};
  for (const V3 &t : ts) m += t;
  m = m * (1.0 / (double)ts.size());
  double v = 0;
  for (const V3 &t : ts) v += dot(t - m, t - m);
  out.x = x;
  out.tilt = L;
  out.stations = held;
  out.med = med;
  out.sd = std::sqrt(v / (double)(ts.size() - 1) / (double)ts.size());
  return true;
}

// Two stations: a tilt about the line through them moves neither; a tilt across it raises one and lowers the other.
bool Solver::LevelAxis(V3 pivot, V3 axis, AxisR &out) {
  if (!has_x_) return false;
  std::vector<std::string> keys;
  std::vector<V3> S0, Z0;
  Stations(keys, S0, Z0);
  if (S0.size() < 2) return false;
  const double now = seen_;
  Rays r = GetRays(std::max(now - WIN, since_));
  if (r.size() < 200) return false;
  auto fit = [&](const Rays &rr, double &th, double *med) {
    X4 x = x_;
    double t = 0;
    std::vector<V3> S(S0.size()), Z(Z0.size());
    for (double gate : {GATE, 0.6}) {
      M3 L = Tilt(t * axis.x, t * axis.z);
      for (size_t k = 0; k < S0.size(); k++) { S[k] = pivot + L * (S0[k] - pivot); Z[k] = L * Z0[k]; }
      FitR f = Fit(x, S, Z, rr, now, gate, nullptr, &pivot, DimGate(), &axis);
      if (!f.ok) return false;
      x = f.x;
      t += f.theta;
    }
    th = t;
    if (med) {  // each station seen from LEVEL_CELLS (head, direction) cells
      M3 L = Tilt(t * axis.x, t * axis.z);
      for (size_t k = 0; k < S0.size(); k++) { S[k] = pivot + L * (S0[k] - pivot); Z[k] = L * Z0[k]; }
      std::vector<int> cells;
      Support(x, S, Z, Thin(rr), INLIER, cells);
      for (int c : cells)
        if (c < LEVEL_CELLS) return false;
      std::vector<V3> P, Zq;
      Predict(x, S, Z, P, Zq);
      std::vector<double> in;
      for (size_t n = 0; n < rr.size(); n++) {
        int k;
        double a;
        Nearest(P, Zq, rr.O[n], rr.D[n], k, a);
        if (a < INLIER) in.push_back(a);
      }
      if (in.empty()) return false;
      *med = Median(in);
    }
    return true;
  };
  if (!fit(r, out.theta, &out.med) || out.med > LEVEL_MED) return false;
  std::vector<double> ts;
  double t0 = r.T.front(), t1 = r.T.back();
  for (int q = 0; q < 4; q++) {
    Rays s;
    for (size_t n = 0; n < r.size(); n++)
      if (r.T[n] >= t0 + (t1 - t0) * q / 4 && r.T[n] < t0 + (t1 - t0) * (q + 1) / 4 + (q == 3 ? 1 : 0)) {
        s.T.push_back(r.T[n]); s.G.push_back(r.G[n]); s.O.push_back(r.O[n]); s.D.push_back(r.D[n]);
        s.C.push_back(r.C[n]); s.B.push_back(r.B[n]); s.A.push_back(r.A[n]);
      }
    double th;
    if (s.size() >= 50 && fit(s, th, nullptr)) ts.push_back(th);
  }
  out.slices = (int)ts.size();
  if (ts.size() < 3) return false;
  double m = 0, v = 0;
  for (double t : ts) m += t;
  m /= ts.size();
  for (double t : ts) v += (t - m) * (t - m);
  out.sd = std::sqrt(v / (ts.size() - 1) / ts.size());
  return true;
}

void Solver::Relevel(const X4 &x) {
  x_ = anchor_ = x;
  has_x_ = has_anchor_ = true;
  has_acq_x_ = false;  // the acquisition candidate belongs to the stations before the level
}

}  // namespace lhsync
