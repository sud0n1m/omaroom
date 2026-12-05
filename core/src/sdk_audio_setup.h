#pragma once
#include "zoom_sdk_def.h"
namespace zc::detail {
// Used by both Start and Join. isAudioOff disables the audio transport; it is
// not a mute preference. Set mute BEFORE enabling/connecting audio so a muted
// join cannot briefly transmit. Refuse the join if that setting fails.
template<class Params,class Settings>
ZOOMSDK::SDKError prepare_meeting_audio(Params& params,Settings* settings,bool muted) {
  params.isAudioOff=false;
  if (!settings) return ZOOMSDK::SDKERR_UNINITIALIZE;
  auto result=settings->EnableAlwaysMuteMicWhenJoinVoip(muted);
  if (result!=ZOOMSDK::SDKERR_SUCCESS) return result;
  return settings->EnableAutoJoinAudio(true);
}
}
