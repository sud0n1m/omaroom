#pragma once
#include "zc/client.h"
namespace zc {
struct MeetingStatusInfo { MeetingState state; MeetingAction action; std::string message; bool announce = false; };
// SDK 7.1.5 wire values; tested against the installed headers when available.
MeetingStatusInfo meeting_status(int status, int reason, MeetingState previous);
// The SDK tears a failed join down with Disconnecting/Ended/Idle; those must
// not replace the failure reason (observed with MeetingFailCode=63, 2026-10-20).
constexpr bool keeps_failure(MeetingState current, int status) {
  return current == MeetingState::Failed && (status == 0 || status == 4 || status == 7);
}
}
