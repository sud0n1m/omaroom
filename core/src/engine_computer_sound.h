#pragma once
#include "meeting_service_components/meeting_sharing_interface.h"
#include <array>
#include <string>
namespace zc::detail {
// Probe only: SDK acceptance does not establish remote audibility.
class EngineComputerSound {
 public:
  template<class Share,class Log> void prepare(Share* s,Log log) {
    using namespace ZOOM_SDK_NAMESPACE;
    if (active_) return;
    active_=true;
    const auto result=s->GetAudioShareMode(mode_); mode_valid_=result==SDKERR_SUCCESS;
    log("engine GetAudioShareMode SDKError="+std::to_string(result)+" mode="+std::to_string(mode_));
    enabled_=s->IsEnableShareComputerSoundOn();
    log("engine previous IsEnableShareComputerSoundOn="+std::to_string(enabled_));
    during_=s->IsEnableShareComputerSoundOnWhenSharing();
    log("engine previous IsEnableShareComputerSoundOnWhenSharing="+std::to_string(during_));
    log("engine SetAudioShareMode(Stereo) SDKError="+std::to_string(s->SetAudioShareMode(AudioShareMode_Stereo)));
    log("engine EnableShareComputerSound(true) SDKError="+std::to_string(s->EnableShareComputerSound(true)));
    log("engine IsEnableShareComputerSoundOn="+std::to_string(s->IsEnableShareComputerSoundOn()));
    constexpr std::array types={SHARE_TYPE_UNKNOWN,SHARE_TYPE_AS,SHARE_TYPE_DS,SHARE_TYPE_WB,SHARE_TYPE_AIRHOST,
      SHARE_TYPE_CAMERA,SHARE_TYPE_DATA,SHARE_TYPE_VIDEO_FILE,SHARE_TYPE_FRAME,SHARE_TYPE_DOCUMENT,SHARE_TYPE_COMPUTER_AUDIO};
    for (auto type:types) log("engine IsSupportShareWithComputerSound type="+std::to_string(type)+" supported="+
      std::to_string(s->IsSupportShareWithComputerSound(type)));
  }
  template<class Share,class Log> void sending(Share* s,Log log) {
    if (!active_ || began_) return;
    began_=true;
    log("engine IsCurrentSharingSupportShareWithComputerSound="+std::to_string(s->IsCurrentSharingSupportShareWithComputerSound()));
    const bool enabled=s->IsEnableShareComputerSoundOnWhenSharing();
    log("engine IsEnableShareComputerSoundOnWhenSharing="+std::to_string(enabled));
    if (!enabled) {
      log("engine EnableShareComputerSoundWhenSharing(true) SDKError="+std::to_string(s->EnableShareComputerSoundWhenSharing(true)));
      log("engine IsEnableShareComputerSoundOnWhenSharing="+std::to_string(s->IsEnableShareComputerSoundOnWhenSharing()));
    }
  }
  template<class Share,class Log> void restore(Share* s,Log log) {
    if (!active_) return;
    if (began_) {
      log("engine restore EnableShareComputerSoundWhenSharing("+std::to_string(during_)+") SDKError="+
        std::to_string(s->EnableShareComputerSoundWhenSharing(during_)));
      log("engine restored IsEnableShareComputerSoundOnWhenSharing="+std::to_string(s->IsEnableShareComputerSoundOnWhenSharing()));
    }
    log("engine restore EnableShareComputerSound("+std::to_string(enabled_)+") SDKError="+std::to_string(s->EnableShareComputerSound(enabled_)));
    log("engine restored IsEnableShareComputerSoundOn="+std::to_string(s->IsEnableShareComputerSoundOn()));
    if (mode_valid_) log("engine restore SetAudioShareMode("+std::to_string(mode_)+") SDKError="+std::to_string(s->SetAudioShareMode(mode_)));
    else log("engine restore audio mode skipped: initial GetAudioShareMode failed");
    auto mode=ZOOM_SDK_NAMESPACE::AudioShareMode_Mono;
    const auto result=s->GetAudioShareMode(mode);
    log("engine restored GetAudioShareMode SDKError="+std::to_string(result)+" mode="+std::to_string(mode));
    *this={};
  }
  bool active() const { return active_; }
 private:
  ZOOM_SDK_NAMESPACE::AudioShareMode mode_=ZOOM_SDK_NAMESPACE::AudioShareMode_Mono;
  bool active_=false,began_=false,mode_valid_=false,enabled_=false,during_=false;
};
// Keep the null custom audio source and pre-registration ordering testable.
template<class Share,class Helper,class Screen,class Log>
auto start_engine_picture(EngineComputerSound& engine,Share* s,Helper* helper,Screen* screen,Log log) {
  engine.prepare(s,log);
  return helper->setExternalShareSource(screen,nullptr);
}
}
