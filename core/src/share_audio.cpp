#include "share_audio.h"
namespace zc::detail {
using namespace ZOOM_SDK_NAMESPACE;
ShareAudio::ShareAudio(std::function<bool(ShareAudioBlock&)> render,std::function<void(std::string)> log)
  :render_(std::move(render)),diagnostic_(std::move(log)) {}
void ShareAudio::prepare() { std::lock_guard lock(mutex_); health_.reset(); enabled_=true; sender_=nullptr; count_=0; last_result_=-1; }
void ShareAudio::stop() { std::lock_guard lock(mutex_); enabled_=false; sender_=nullptr; }
std::string ShareAudio::error() const {
  std::lock_guard lock(mutex_);
  return health_.error();
}
bool ShareAudio::sending() const { std::lock_guard lock(mutex_); return enabled_&&sender_&&health_.healthy(); }
void ShareAudio::onStartSendAudio(IZoomSDKShareAudioSender* sender) {
  std::lock_guard lock(mutex_); if (!enabled_) return;
  sender_=sender; next_=Clock::now(); diagnostic_("share audio onStartSendAudio");
}
void ShareAudio::onStopSendAudio() {
  std::lock_guard lock(mutex_); sender_=nullptr; diagnostic_("share audio onStopSendAudio");
}
void ShareAudio::tick(Clock::time_point now) {
  std::lock_guard lock(mutex_);
  if (!enabled_ || !sender_ || now<next_) return;
  next_+=std::chrono::milliseconds(10);
  // Do not burst old audio after a stalled worker.
  if (now-next_>std::chrono::milliseconds(20)) next_=now+std::chrono::milliseconds(10);
  ShareAudioBlock block{}; if (!render_(block)) return;
  const int result=sender_->sendShareAudio(reinterpret_cast<char*>(block.data()),sizeof(block),48000,ZoomSDKAudioChannel_Stereo);
  health_.record(result);
  ++count_;
  if (last_result_!=result || count_%100==0) {
    diagnostic_("share audio sendShareAudio SDKError="+std::to_string(result)+" blocks="+std::to_string(count_)+" bytes=1920 rate=48000 channels=2");
    last_result_=result;
  }
}
}
