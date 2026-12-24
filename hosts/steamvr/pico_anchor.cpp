#include "hosts/steamvr/steamvr_host.h"
#include <algorithm>
#include <cmath>

namespace lhsync {
namespace {
V3 At(const Transform &x,V3 p) { return ToM3(x.q)*p+x.t; }
bool Consistent(const hand::Fit &a,const hand::Fit &b) {
  return a.device==b.device && norm(a.mount-b.mount)<.026 &&
         QuatDeg(a.x.q,b.x.q)<1.1 && norm(At(a.x,b.pivot)-At(b.x,b.pivot))<.026;
}
bool SameFrame(const StationSnapshot &a,const StationSnapshot &b) {
  if (a.room!=b.room) return false;
  int stable=0;
  for (const auto &s:a.stations) {
    auto other=PicoGeometry::Find(b,s.serial);
    if (!other) return false;
    if (PicoGeometry::Near(s,*other,.055,2.0)) ++stable;
  }
  return stable>=2;
}
}  // namespace

// Called before the display transform, visibility filtering and prediction.
// Never wait for the solver on a pose thread.
void SteamVrHost::AnchorPose(int index,double now,V3 p,Quat q) {
  if (!PlausiblePose(p,q) || norm(p)>100) return;
  std::unique_lock<std::mutex> guard(anchor_mutex_,std::try_to_lock);
  if (!guard || !anchor_collect_.load()) return;
  if (index==-2) {
    // Detect a recenter without retaining a history of head poses.
    const double gap=now-previous_head_.time;
    if (previous_head_.time>0 && gap>0 &&
        ((gap<.08 && (norm(previous_head_.p-p)>.45 || QuatDeg(previous_head_.q,q)>55)) || gap>4.))
      frame_jump_=true;
    previous_head_={now,p,q};
    return;
  }
  auto &stream=anchor_poses_[index];
  if (!stream.empty() && now-stream.back().time<.007) return;
  while (!stream.empty() && (now-stream.front().time>18 || stream.size()>=2600)) stream.pop_front();
  stream.push_back({now,p,ToQuat(ToM3(q))});
}

void SteamVrHost::ResetAnchor() {
  if (!anchor_collect_.exchange(false)) return;
  {
    std::lock_guard<std::mutex> guard(anchor_mutex_);
    anchor_poses_.clear();
    previous_head_={};
    frame_jump_=false;
  }
  if (locked_.x.active) Emit("pico.hand_reset");
  paired_=-1;
  recent_=false;
  lead_=0;
  residual_=-1;
  locked_={};
  pending_={};
  shown_={};
  anchor_room_={};
  next_solve_=next_report_=last_fit_=last_step_=-1;
}

Transform SteamVrHost::RefineRoom(const Transform &camera,bool enabled,bool paused) {
  const double now=runtime_.Now();
  if (frame_jump_.load()) ResetAnchor();
  if (enabled && automatic_.load() && anchor_collect_.load() && filtered_.held &&
      filtered_.room==anchor_room_.room && filtered_.stations.size()<3 && now-last_full_room_<4.) {
    recent_=false;
    return shown_.active?shown_:camera;
  }
  if (!enabled || !automatic_.load() || filtered_.stations.size()!=3 ||
      filtered_.origin!=StationOrigin::OpenHouse || !filtered_.held ||
      !std::all_of(filtered_.stations.begin(),filtered_.stations.end(),
                   [](const StationPose &p){return p.generation==Generation::V1;})) {
    ResetAnchor();
    return camera;
  }
  if (anchor_collect_.load() && !SameFrame(anchor_room_,filtered_)) ResetAnchor();
  last_full_room_=now;
  if (!anchor_collect_.load()) {
    anchor_room_=filtered_;
    anchor_collect_=true;
  }
  const double dt=std::clamp(now-last_step_,0.,.1);
  last_step_=now;
  if (paused) return shown_.active?shown_:camera;
  if (now>=next_solve_) {
    next_solve_=now+1;
    std::map<int,hand::Stream> streams;
    {
      std::lock_guard<std::mutex> guard(anchor_mutex_);
      for (auto &entry:anchor_poses_) {
        auto &q=entry.second;
        while (!q.empty() && now-q.front().time>18) q.pop_front();
        if (!q.empty() && now-q.back().time<.3) streams[entry.first].assign(q.begin(),q.end());
      }
    }
    const auto &right=streams[-1];
    hand::Fit best;
    int matches=0;
    for (const auto &entry:streams) {
      if (entry.first<0) continue;
      auto f=hand::Estimate(right,entry.second,entry.first);
      if (!f.x.active) continue;
      ++matches;
      best=f;
    }
    if (matches!=1) best={};
    if (best.x.active && pending_.x.active && Consistent(pending_,best)) {
      const bool first=!locked_.x.active;
      const Transform old=first?camera:locked_.x;
      const double distance=old.active?norm(At(best.x,best.pivot)-At(old,best.pivot)):0;
      const double turn=old.active?QuatDeg(best.x.q,old.q):0;
      if (distance<(first?.55:.24) && turn<(first?20.:8.) && (first || best.device==locked_.device)) {
        if (first) shown_=camera.active?camera:best.x;
        if (first || distance>.007 || turn>.25) locked_=best;
        last_fit_=now;
        paired_=best.device;
        residual_=1000*best.median;
        lead_=std::clamp(best.lag,0.,.04);
        if (first || now>=next_report_) {
          Emit(first?"pico.hand_lock":"pico.hand_check",
               {FInt("device",best.device),FInt("held_out",best.samples),FNum("lag_ms",1000*best.lag,1),
                FNum("mount_mm",1000*norm(best.mount),1),FNum("median_mm",1000*best.median,1),
                FNum("p90_mm",1000*best.p90,1),FNum("angle90_deg",best.angle90,2),
                FBool("reference",old.active),FNum("delta_mm",distance*1000,1),FNum("turn_deg",turn,2)});
          next_report_=now+10;
        }
      }
    }
    pending_=best;
    if (now>=next_report_) {
      Emit("pico.hand_wait",{FInt("controller_samples",(int)right.size()),FInt("trackers",(int)streams.size()-1),
           FInt("matches",matches),FBool("holding",locked_.x.active)});
      next_report_=now+10;
    }
  }
  if (!locked_.x.active) return camera;
  recent_=now-last_fit_<3;
  // Keep the last accepted room while stationary or after detaching.
  // Limit changes about a fixed point, never about the user's head.
  const auto &target=locked_.x;
  V3 pivot=locked_.pivot, start=At(shown_,pivot), delta=At(target,pivot)-start;
  double step=std::min({1.,.07*dt/std::max(1e-9,norm(delta)),2.*dt/std::max(1e-9,QuatDeg(shown_.q,target.q))});
  shown_.q=Slerp(shown_.q,target.q,step);
  shown_.t=start+delta*step-ToM3(shown_.q)*pivot;
  return shown_;
}
}  // namespace lhsync
