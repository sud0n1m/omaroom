#include "zc/meeting_status.h"
namespace zc {
MeetingStatusInfo meeting_status(int status, int reason, MeetingState previous) {
  using S=MeetingState; using A=MeetingAction;
  if (status==6) {
    switch (reason) {
#define ZC_FAILURE(name, value, action, message) case value: return {S::Failed,A::action,message};
#include "meeting_failures.inc"
#undef ZC_FAILURE
      default: return {S::Failed,A::Retry,"Zoom could not connect (failure " + std::to_string(reason) + "). Retry or go back."};
    }
  }
  if (status==7) {
    switch (reason) {
      case 0: return {S::Ended,A::Back,"You left the meeting."};
      case 1: return {S::Ended,A::Back,"The host removed you from the meeting."};
      case 2: return {S::Ended,A::Back,"The host ended the meeting."};
      case 3: return {S::Ended,A::Retry,"Waiting for the host timed out. Retry when the host is ready."};
      case 4: return {S::Ended,A::Back,"The meeting ended because no attendees remained."};
      case 5: return {S::Ended,A::Back,"The host started another meeting."};
      case 6: return {S::Ended,A::Back,"The meeting reached its time limit."};
      case 7: return {S::Ended,A::Retry,"Zoom ended the connection for an unspecified reason."};
      case 8: return {S::Ended,A::Back,"The authorizing user left the meeting."};
      default: return {S::Ended,A::Retry,"Zoom ended the connection (reason " + std::to_string(reason) + ")."};
    }
  }
  switch (status) {
    case 0: return {S::Idle,A::Back,"Ready to join a meeting."};
    case 1: return {S::Connecting,A::Wait,"Connecting to Zoom. Please wait."};
    case 2: return {S::WaitingForHost,A::Wait,"Waiting for the host to start the meeting."};
    case 3: return {S::InMeeting,A::Wait,"Connected to the meeting."};
    case 4: return {S::Leaving,A::Wait,"Disconnecting from Zoom. Please wait."};
    case 5: return {S::Reconnecting,A::Wait,"Connection lost. Zoom is reconnecting; please wait."};
    case 8: return {previous,A::Wait,"Zoom is checking the meeting connection. Please wait.",true};
    case 9: return {previous,A::Wait,"The host locked the meeting; new participants cannot join.",true};
    case 10: return {previous,A::Wait,"The host unlocked the meeting.",true};
    case 11: return {S::InWaitingRoom,A::Wait,"You are in the waiting room. Wait for the host to admit you."};
    case 12: return {previous,A::Wait,"Zoom is promoting you to webinar panelist. Please wait.",true};
    case 13: return {previous,A::Wait,"Zoom is changing your webinar role to attendee. Please wait.",true};
    case 14: return {previous,A::Wait,"Joining the breakout room. Please wait.",true};
    case 15: return {previous,A::Wait,"Returning from the breakout room. Please wait.",true};
    default: return {previous,A::Wait,"Waiting for Zoom (status " + std::to_string(status) + ")."};
  }
}
}
