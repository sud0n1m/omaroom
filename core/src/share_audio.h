#pragma once
#include "zc/share_audio.h"
#include "sound_send_health.h"
#include "rawdata/rawdata_share_source_helper_interface.h"
#include <chrono>
#include <functional>
#include <mutex>
namespace zc::detail {
// Client-lifetime SDK delegate. The worker calls tick every ~5 ms; the source
// is rendered only after the SDK supplies a sender, at a 10 ms cadence.
class ShareAudio final : public ZOOM_SDK_NAMESPACE::IZoomSDKShareAudioSource {
 public:
  using Clock=std::chrono::steady_clock;
  explicit ShareAudio(std::function<bool(ShareAudioBlock&)> render,
                      std::function<void(std::string)> diagnostic);
  void prepare();
  void stop(); // drains any send before returning, rejects late starts
  void tick(Clock::time_point now=Clock::now());
  bool sending() const;
  std::string error() const;
  void onStartSendAudio(ZOOM_SDK_NAMESPACE::IZoomSDKShareAudioSender*) override;
  void onStopSendAudio() override;
 private:
  mutable std::recursive_mutex mutex_;
  ZOOM_SDK_NAMESPACE::IZoomSDKShareAudioSender* sender_=nullptr;
  bool enabled_=false;
  Clock::time_point next_{};
  int last_result_=-1;
  SoundSendHealth health_;
  uint64_t count_=0;
  std::function<bool(ShareAudioBlock&)> render_;
  std::function<void(std::string)> diagnostic_;
};
}
