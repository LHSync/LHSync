// Reference frame: lighthouse space (raw) to the reference frame pinned by room.json, then levelled.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/math/mat.h"
#include "core/math/vec.h"
#include "core/room/room_file.h"
#include "core/room/constants.h"
#include "core/room/station.h"

namespace lhsync {


using StationMap = std::map<std::string, std::pair<V3, M3>>;  // station id -> pose (m, rotation)

// Rotation R with R (a - ca) closest to b - cb for the points marked in use; ca, cb their centroids.
double FitTurn(const std::vector<V3> &a, const std::vector<V3> &b, const std::vector<char> &use, const M3 &prev, M3 &R,
               V3 &ca, V3 &cb);

class ReferenceFrame {
 public:
  struct Change {
    enum Kind { kLeftOut, kTurned } kind = kTurned;
    std::string station;  // kLeftOut: the station left out of the fit
    double off_m = 0;     // kLeftOut: its distance from its fitted place
    double deg = 0;       // kTurned: angle between lighthouse space and the reference frame
    bool ok = false;      // kTurned: the frame is accepted
  };
  using Listener = std::function<void(const Change &)>;

  // f: the room file the frame reads (held by reference).
  ReferenceFrame(const RoomFile &f, Listener listener) : f_(f), listener_(std::move(listener)) {}

  void Update(const StationMap &raw);
  bool layout() const { return f_.loaded && (f_.ref.size() >= 3 || (room_ && !f_.ref.empty())); }
  void SetRoom(bool on) {
    if (on != room_) refit_ = true;
    room_ = on;
  }
  bool room() const { return room_; }
  // The next Update fits a held room again. turn: the frame's turn as the stations' orientations give it. The places of
  // two stations, or of stations in a line, give the turn about +y only.
  void Refit(const M3 &turn = M3()) {
    refit_ = true;
    turn_ = turn;
  }
  const std::string &left() const { return left_; }  // station the layout fit leaves out, "" for none
  double miss() const { return miss_; }              // m, largest miss of the stations the layout fit keeps
  // Raw pose to reference frame, levelled and tilted by gravity.
  void Apply(V3 p, const M3 &R, V3 &po, M3 &Ro) const {
    po = oref_ + C_ * (p - o_);
    Ro = C_ * R;
  }
  // Raw pose to reference frame before the level.
  void Unlevelled(V3 p, const M3 &R, V3 &po, M3 &Ro) const {
    po = oref_ + Cs_ * (p - o_);
    Ro = Cs_ * R;
  }
  // p_ref = C p_raw + t.
  void Rotation(M3 &C, V3 &t) const {
    C = C_;
    t = oref_ - C_ * o_;
  }
  // The gravity tilt levels the frame in place of the room file's level, from the next Update.
  void SetGravity(bool on, const M3 &tilt) {
    grav_ = on;
    G_ = tilt;
  }
  const M3 &gravity() const { return GC_; }        // gravity tilt in use; identity when none
  M3 Anchored() const { return f_.level * Cs_; }  // raw to reference frame with the room file's level
  const M3 &Turn() const { return Cs_; }          // raw to reference frame before any level
  int ok() const { return ok_; }                  // 1 accepted, 0 rejected, -1 not updated yet
  void Reset();

 private:
  const RoomFile &f_;
  Listener listener_;
  M3 C_, Cs_;
  M3 G_, GC_;
  M3 turn_;  // Refit's, for the next layout fit
  bool grav_ = false;
  V3 o_, oref_;
  int ok_ = -1;
  std::string left_;
  double miss_ = 0;
  bool room_ = false, refit_ = false;
  bool Layout(const StationMap &raw, M3 &Cs, V3 &o, std::string &left, double &off, double &miss) const;
};

}  // namespace lhsync
