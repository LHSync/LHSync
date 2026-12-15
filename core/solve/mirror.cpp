// The mirror check and the evidence of the lighthouse devices worn or held.
#include "core/solve/solver.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <unordered_map>

#include "core/math/linalg.h"
#include "core/solve/body.h"
#include "core/solve/constants.h"
#include "core/solve/identity.h"
#include "core/solve/rays.h"

namespace lhsync {

// The motion of the devices first: worn or held, they follow the head, and an alignment and its mirror (turned 180 deg)
// move them opposite ways.
int Solver::BodyFavours(const X4 &a, const X4 &b, double &da, double &db, std::string &how, double *ma_out,
                        double *mb_out) const {
  how.clear();
  da = body_ ? body_(a) : NAN;
  db = body_ ? body_(b) : NAN;
  double moved = 0, ma = motion_ ? motion_(a, moved) : NAN, mb = motion_ ? motion_(b, moved) : NAN;
  if (ma_out) *ma_out = ma;
  if (mb_out) *mb_out = mb;
  int by_motion = 0, by_place = 0;
  std::string how_motion, how_place;
  if (std::isfinite(ma) && std::isfinite(mb) && moved >= kBodyMoved && std::max(ma, mb) >= kBodyCorr &&
      std::fabs(ma - mb) >= 2 * kBodyCorr) {
    by_motion = ma > mb ? 1 : 2;
    how_motion = "motion";
  }
  if (std::isfinite(da) && std::isfinite(db) && std::min(da, db) < kBodyNear && std::fabs(da - db) > kBodyGap) {
    by_place = da < db ? 1 : 2;
    how_place = "place";
  }
  // Motion and distance favour opposite alignments: neither counts, the current fit stays.
  if (by_motion && by_place && by_motion != by_place) {
    how = "disagree";
    return 0;
  }
  how = by_motion ? how_motion : how_place;
  return by_motion ? by_motion : by_place;
}

// Two stations facing each other at about the same height fit their swapped places almost as well: the alignment turned
// 180 deg about their midpoint, which puts every other lighthouse device across the room.
void Solver::CheckMirror(X4 &best, int &bs, const std::vector<V3> &S, const std::vector<V3> &Z, const Rays &r,
                         const Rays &t, double now) {
  acq_forced_ = false;
  acq_wait_ = false;
  std::vector<int> c;
  Support(best, S, Z, t, INLIER, c);
  size_t a = 0, b = 1;  // the two best-seen stations
  if (c[b] > c[a]) std::swap(a, b);
  for (size_t k = 2; k < c.size(); k++) {
    if (c[k] > c[a]) { b = a; a = k; }
    else if (c[k] > c[b]) b = k;
  }
  // The stations' spacing and heights differ from the places the cameras see: the exact mirror starts a few degrees
  // off, its refit starts with a wide gate.
  X4 m = Mirror(best, S[a], S[b]);
  for (double gate : {2.0, 1.0, 0.6}) {
    FitR f = Fit(m, S, Z, r, now, gate, nullptr);
    if (!f.ok) break;
    m = f.x;
  }
  if (Apart(m, best, S) < kMirrorSame) { tie_since_ = -1; return; }  // the mirror converged to the best fit
  std::vector<int> cm;
  Support(m, S, Z, t, INLIER, cm);
  int sm = Score(cm);
  // Under ACQ / 2 neither fit can be taken (Step): no tie.
  if (std::max(bs, sm) < ACQ / 2) { amb_state_ = 0; tie_since_ = -1; return; }
  // Within a factor 2 of thinned support the two are a tie.
  if (sm * 2 < bs) { amb_state_ = 0; tie_since_ = -1; return; }  // clearly worse: no tie
  if (bs * 2 < sm) { amb_state_ = 0; tie_since_ = -1; best = m; bs = sm; return; }
  double db, dm, mcb = NAN, mcm = NAN;
  std::string how;
  int fav = BodyFavours(best, m, db, dm, how, &mcb, &mcm);
  bool pick_m = false;
  int state;
  const char *outcome;
  if (fav) {
    pick_m = fav == 2;
    state = pick_m ? 1 : 2;
    outcome = pick_m ? "mirror" : "fit";
  } else if (has_x_) {
    pick_m = Apart(m, x_, S) < Apart(best, x_, S);
    state = how.empty() ? 3 : 5;
    outcome = "current";
  } else {
    state = how.empty() ? 4 : 6;
    outcome = "undecided";
    std::vector<std::string> keys;
    std::vector<V3> S2, Z2;
    Stations(keys, S2, Z2);
    int own = 0;  // stations with a channel of their own
    {
      std::lock_guard<std::mutex> g(m_);
      std::vector<int> ch;
      for (const std::string &k : keys) {
        auto it = ch_.find(k);
        if (it != ch_.end() && it->second > 0) ch.push_back(it->second);
      }
      for (int v : ch) own += std::count(ch.begin(), ch.end(), v) == 1;
    }
    if (own >= 2) {
      RotorCtx ctx;
      RotorId ib, im;
      bool scored = RotorContext(keys, ctx) && RotorNaming(ctx, best, keys.size(), S, Z, ib) &&
                    RotorNaming(ctx, m, keys.size(), S, Z, im);
      if (tie_since_ < 0) tie_since_ = now;
      if (scored && std::fabs(ib.gain - im.gain) > kSwapGain) {
        pick_m = im.gain < ib.gain;
        state = pick_m ? 7 : 8;
        outcome = pick_m ? "mirror" : "fit";
        how = "rotor";
      } else if (!scored && now - tie_since_ < kMirrorWait) {
        state = 9;
        outcome = "wait";
        acq_wait_ = true;
      }
    }
  }
  if (state != 9) tie_since_ = -1;
  if (state != amb_state_) {
    std::vector<Field> f{FNum("yaw_deg", best[0] * kDeg, 1), FInt("support", bs), FNum("mirror_yaw_deg", m[0] * kDeg, 1),
                         FInt("mirror_support", sm), FStr("outcome", outcome)};
    AddBody(f, how, db, dm, mcb, mcm);
    emit_("mirror.tie", f);
  }
  amb_state_ = state;
  X4 other = pick_m ? best : m;
  if (pick_m) { best = m; bs = sm; }
  // acq_forced_: the devices' evidence turns the current fit into its own mirror.
  acq_forced_ = (state == 1 || state == 2) && has_x_ && Apart(best, x_, S) > kMirrorSame && Apart(other, x_, S) < kFar;
}

}  // namespace lhsync
