#include "zc/meeting_status.h"
#include <cassert>
#ifdef ZC_STATUS_SDK
#include "meeting_service_interface.h"
using namespace ZOOM_SDK_NAMESPACE;
#define ZC_FAILURE(name, value, action, message) static_assert(name==value);
#include "meeting_failures.inc"
#undef ZC_FAILURE
static_assert(MEETING_STATUS_IDLE==0);
static_assert(MEETING_STATUS_CONNECTING==1);
static_assert(MEETING_STATUS_WAITINGFORHOST==2);
static_assert(MEETING_STATUS_INMEETING==3);
static_assert(MEETING_STATUS_DISCONNECTING==4);
static_assert(MEETING_STATUS_RECONNECTING==5);
static_assert(MEETING_STATUS_FAILED==6);
static_assert(MEETING_STATUS_ENDED==7);
static_assert(MEETING_STATUS_UNKNOWN==8);
static_assert(MEETING_STATUS_LOCKED==9);
static_assert(MEETING_STATUS_UNLOCKED==10);
static_assert(MEETING_STATUS_IN_WAITING_ROOM==11);
static_assert(MEETING_STATUS_WEBINAR_PROMOTE==12);
static_assert(MEETING_STATUS_WEBINAR_DEPROMOTE==13);
static_assert(MEETING_STATUS_JOIN_BREAKOUT_ROOM==14);
static_assert(MEETING_STATUS_LEAVE_BREAKOUT_ROOM==15);
static_assert(EndMeetingReason_None==0);
static_assert(EndMeetingReason_KickByHost==1);
static_assert(EndMeetingReason_EndByHost==2);
static_assert(EndMeetingReason_JBHTimeOut==3);
static_assert(EndMeetingReason_NoAttendee==4);
static_assert(EndMeetingReason_HostStartAnotherMeeting==5);
static_assert(EndMeetingReason_FreeMeetingTimeOut==6);
static_assert(EndMeetingReason_Undefined==7);
static_assert(EndMeetingReason_DueToAuthorizedUserLeave==8);
#endif
int main() {
  using namespace zc;
#define ZC_FAILURE(name, value, act, msg) { auto i=meeting_status(6,value,MeetingState::Connecting); assert(i.state==MeetingState::Failed && i.action==MeetingAction::act && i.message==msg); }
#include "meeting_failures.inc"
#undef ZC_FAILURE
  for (int s=0;s<=15;++s) assert(!meeting_status(s,0,MeetingState::InMeeting).message.empty());
  for (int r=0;r<=8;++r) assert(meeting_status(7,r,MeetingState::InMeeting).state==MeetingState::Ended);
  assert(meeting_status(9,0,MeetingState::InMeeting).announce);
  assert(meeting_status(10,0,MeetingState::InMeeting).announce);
  assert(meeting_status(9,0,MeetingState::InMeeting).state==MeetingState::InMeeting);
  assert(meeting_status(10,0,MeetingState::InWaitingRoom).state==MeetingState::InWaitingRoom);
  assert(meeting_status(6,2,MeetingState::Reconnecting).action==MeetingAction::Retry);
  assert(meeting_status(6,999,MeetingState::Reconnecting).action==MeetingAction::Retry);
  // Failed join teardown (6 then 4/7, or 4 then 6 then 7) keeps the failure.
  for (int s : {0,4,7}) assert(keeps_failure(MeetingState::Failed,s));
  for (int s : {1,2,3,5,6,11}) assert(!keeps_failure(MeetingState::Failed,s));
  for (int s : {0,4,7}) assert(!keeps_failure(MeetingState::InMeeting,s) && !keeps_failure(MeetingState::Leaving,s));
}
