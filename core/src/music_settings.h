#pragma once
#include "virtual_mic_settings.h"
#include <chrono>
namespace zc::detail {
// Original input has no Linux getter: restore the Omaroom preference supplied
// by the caller. Readable auto-gain/echo settings are captured once per mix.
class MusicSettings {
 public:
  template<class Settings,class Log> void update(Settings* settings,bool music,bool original_preference,Log log) {
    if (!settings) return;
    const auto now=std::chrono::steady_clock::now();
    if (music && !active_) {
      auto_adjust_=settings->IsAutoAdjustMicEnabled(); echo_disabled_=settings->IsEchoCancellationDisabled();
      active_=true; dirty_=true;
    }
    if (music && (dirty_ || (!error_.empty() && now>=retry_))) {
      const auto result=configure_virtual_mic(settings,log);
      error_=result==ZOOM_SDK_NAMESPACE::SDKERR_SUCCESS?"":"Music processing settings failed (SDKError="+std::to_string(result)+")";
      retry_=now+std::chrono::seconds(1); dirty_=false;
    } else if (!music && active_) {
      error_.clear();
      auto restore=[&](std::string call,auto result) {
        log("mic mix restore "+call+" SDKError="+std::to_string(result));
        if (result!=ZOOM_SDK_NAMESPACE::SDKERR_SUCCESS) error_="Mic settings restore failed (SDKError="+std::to_string(result)+")";
      };
      restore("DisableEchoCancellation("+std::to_string(echo_disabled_)+")",settings->DisableEchoCancellation(echo_disabled_));
      restore("EnableAutoAdjustMic("+std::to_string(auto_adjust_)+")",settings->EnableAutoAdjustMic(auto_adjust_));
      restore("EnableMicOriginalInput("+std::to_string(original_preference)+", user preference; no Linux getter)",settings->EnableMicOriginalInput(original_preference));
      active_=false; dirty_=false;
    }
  }
  void reapply_next() { if (active_) dirty_=true; }
  std::string error() const { return error_; }
  bool active() const { return active_; }
  void reset() { *this={}; }
 private:
  std::chrono::steady_clock::time_point retry_{};
  std::string error_;
  bool active_=false,dirty_=false,auto_adjust_=false,echo_disabled_=false;
};
}
