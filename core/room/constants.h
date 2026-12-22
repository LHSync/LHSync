// Thresholds of the room: stations and the reference frame (core/room).
#pragma once

namespace lhsync {

constexpr double kMoved = 0.25;       // m. A station this far from its known place has moved.
constexpr double kMaxRot = 3.0;       // deg. Largest turn of the anchor against its pinned pose; camera level limit
                                      // of a fitted room.
constexpr double kLine = 0.3;         // m. Stations within this distance of one line give no 3-D turn.
constexpr double kRoomMoved = 0.001;  // m. Move limit of a station in a held room.
// deg, share. A held room turned as a whole: every station turned by over kRoomTurned since the last step, and the turns
// differ by at most kRoomTurnOff of the turn. A driver that levels its room turns it by about 0.2 deg per step.
constexpr double kRoomTurned = 0.01;
constexpr double kRoomTurnOff = 0.1;

}  // namespace lhsync
