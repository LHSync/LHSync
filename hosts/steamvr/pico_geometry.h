#pragma once
#include "core/math/quat.h"
#include "core/room/station_snapshot.h"

namespace lhsync {

// Service thread only. Keep the source's visibility and settlement flags.
// Never synthesize a missing station or smooth a change of room/frame.
struct PicoGeometry {
  StationSnapshot anchor, pending;
  double last_full = -1, pending_since = -1, changed_since = -1;
  bool holding = false;

  static const StationPose *Find(const StationSnapshot &s, const std::string &key) {
    for (const auto &p : s.stations) if (p.serial == key) return &p;
    return nullptr;
  }
  static bool Near(const StationPose &a, const StationPose &b, double distance, double angle) {
    return norm(a.p-b.p) <= distance && RotDeg(a.R*T(b.R)) <= angle;
  }
  static bool Same(const StationSnapshot &a, const StationSnapshot &b) {
    for (const auto &p : a.stations) {
      auto q=Find(b,p.serial);
      if (!q || !Near(p,*q,.008,.5)) return false;
    }
    return true;
  }
  bool Update(StationSnapshot &s, double now, bool sampling) {
    holding=false;
    if (s.origin!=StationOrigin::OpenHouse || !s.held || s.room.empty() ||
        s.stations.size()>3 || s.placing+(int)s.stations.size()>3 ||
        (!anchor.room.empty() && (anchor.room!=s.room || now-last_full>10))) {
      *this={};
      return false;
    }
    if (s.stations.size()!=3) {
      pending_since=-1;
      return false;
    }
    for (const auto &p : s.stations) {
      if (p.generation!=Generation::V1 || p.serial.empty() || Find(s,p.serial)!=&p) {
        *this={};
        return false;
      }
    }
    last_full=now;
    if (anchor.stations.empty()) {
      if (s.settled) anchor=s;
      return true;
    }
    int stable=0;
    for (const auto &p : s.stations) {
      auto q=Find(anchor,p.serial);
      if (!q || !Near(p,*q,.15,5.0)) {
        *this={};
        return true;
      }
      if (Near(p,*q,.020,1.5)) ++stable;
    }
    if (stable<2) {
      *this={};
      return true;
    }
    if (stable==3) {
      pending_since=changed_since=-1;
      if (!sampling && s.settled) {
        for (auto &ref : anchor.stations) {
          auto p=Find(s,ref.serial);
          ref.p+=(p->p-ref.p)*.01;
          ref.R=ToM3(Slerp(ToQuat(ref.R),ToQuat(p->R),.01));
        }
      }
    } else {
      // Suppress a transient single-station jump. Accept a real change
      // after five settled seconds or release an unstable map after 15 s.
      if (changed_since<0) changed_since=now;
      if (!s.settled) pending_since=-1;
      else if (pending_since<0 || !Same(s,pending)) {
        pending=s;
        pending_since=now;
      }
      if ((pending_since>=0 && now-pending_since>=5) || now-changed_since>=15) {
        *this={};
        if (s.settled) { anchor=s; last_full=now; }
        return true;
      }
      holding=true;
    }
    for (auto &p : s.stations) {
      auto ref=Find(anchor,p.serial);
      p.p=ref->p;
      p.R=ref->R;
    }
    return true;
  }
};

}  // namespace lhsync
