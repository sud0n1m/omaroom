#include "virtual_audio_mic.h"
#include "virtual_mic_settings.h"
#include "audio_level.h"
#include "sound_send_health.h"
#include "rawdata/rawdata_audio_helper_interface.h"
#include "rawdata/zoom_rawdata_api.h"
#include <chrono>
#include <mutex>
namespace zc::detail {
using namespace ZOOM_SDK_NAMESPACE;
struct VirtualAudioMic::Impl final : IZoomSDKVirtualAudioMicEvent {
  using Clock=std::chrono::steady_clock;
  std::recursive_mutex mutex;
  std::function<void(std::string)> diagnostic;
  std::shared_ptr<AudioSource> source;
  IZoomSDKAudioRawDataSender* sender=nullptr;
  IZoomSDKAudioRawDataHelper* helper=nullptr;
  bool sending=false, announced=false;
  uint64_t sample=0, sent=0, attempted=0;
  int last_result=-1;
  Clock::time_point next{};
  AudioRms meter;
  SoundSendHealth health;
  std::string attach_error;
  explicit Impl(std::function<void(std::string)> log):diagnostic(std::move(log)) {}
  void onMicInitialize(IZoomSDKAudioRawDataSender* value) override {
    std::lock_guard lock(mutex); sender=value; diagnostic("virtual mic onMicInitialize rate=48000 channels=1 format=PCM16 (sender-selected; no format request in callback)");
  }
  void onMicStartSend() override {
    std::lock_guard lock(mutex); sending=true; next=Clock::now(); diagnostic("virtual mic onMicStartSend");
  }
  void onMicStopSend() override {
    std::lock_guard lock(mutex); sending=false; diagnostic("virtual mic onMicStopSend");
  }
  void onMicUninitialized() override {
    std::lock_guard lock(mutex); sending=false; sender=nullptr; diagnostic("virtual mic onMicUninitialized");
  }
};
VirtualAudioMic::VirtualAudioMic(std::function<void(std::string)> log):impl_(std::make_unique<Impl>(std::move(log))) {}
VirtualAudioMic::~VirtualAudioMic() { stop(); }
void VirtualAudioMic::source(std::shared_ptr<AudioSource> source) {
  stop(); std::lock_guard lock(impl_->mutex); impl_->source=std::move(source);
  impl_->sample=impl_->sent=impl_->attempted=0; impl_->last_result=-1; impl_->announced=false; impl_->meter=AudioRms{}; impl_->health.reset(); impl_->attach_error.clear();
}
void VirtualAudioMic::attach(IAudioSettingContext* settings,bool configure) {
  auto& s=*impl_;
  { std::lock_guard lock(s.mutex); if (!s.source || s.helper) return; }
  if (configure) configure_virtual_mic(settings,s.diagnostic);
  auto* helper=GetAudioRawdataHelper();
  if (!helper) { std::lock_guard lock(s.mutex); s.attach_error="Sound source unavailable: GetAudioRawdataHelper"; s.diagnostic(s.attach_error); return; }
  const auto result=helper->setExternalAudioSource(&s);
  s.diagnostic("setExternalAudioSource SDKError="+std::to_string(result));
  { std::lock_guard lock(s.mutex); s.attach_error=result==SDKERR_SUCCESS?"":"Sound source attach failed (SDKError="+std::to_string(result)+")"; if (result==SDKERR_SUCCESS) s.helper=helper; }
}
void VirtualAudioMic::stop() {
  auto& s=*impl_; IZoomSDKAudioRawDataHelper* helper;
  { std::lock_guard lock(s.mutex); s.sending=false; s.sender=nullptr; helper=s.helper; s.helper=nullptr; }
  // Do not hold the send mutex while SDK unregister drains callbacks.
  if (helper) s.diagnostic("setExternalAudioSource(null) SDKError="+std::to_string(helper->setExternalAudioSource(nullptr)));
}
bool VirtualAudioMic::started() const {
  std::lock_guard lock(impl_->mutex); return impl_->sending && impl_->sender;
}
bool VirtualAudioMic::sending() const {
  std::lock_guard lock(impl_->mutex); return impl_->sending && impl_->sender && impl_->health.healthy();
}
std::string VirtualAudioMic::error() const {
  std::lock_guard lock(impl_->mutex); return impl_->attach_error.empty()?impl_->health.error():impl_->attach_error;
}
void VirtualAudioMic::tick() {
  auto& s=*impl_; std::lock_guard lock(s.mutex);
  const auto now=Impl::Clock::now();
  if (!s.source || !s.sending || !s.sender || now<s.next) return;
  AudioBlock pcm; s.source->render(s.sample,pcm); s.sample+=pcm.size();
  s.meter.pcm16(reinterpret_cast<const char*>(pcm.data()),sizeof(pcm),48000,1,[&](float) {
    // Log the end of each 100 ms PCM window, before SDK voice processing.
    const auto reading=s.meter.reading();
    s.diagnostic("virtual mic PCM sample="+std::to_string(s.sample)+
      " rms_dbfs="+std::to_string(reading.rms_db)+" peak_dbfs="+std::to_string(reading.peak_db));
  });
  const auto result=s.sender->send(reinterpret_cast<char*>(pcm.data()),sizeof(pcm),48000,ZoomSDKAudioChannel_Mono);
  s.health.record(result);
  ++s.attempted; if (result==SDKERR_SUCCESS) ++s.sent;
  if (result==SDKERR_SUCCESS && !s.announced) {
    s.announced=true; s.diagnostic("virtual mic tone streaming");
  }
  if (result!=s.last_result || s.attempted%100==0) {
    s.diagnostic("virtual mic send SDKError="+std::to_string(result)+" sent="+std::to_string(s.sent)+" attempted="+std::to_string(s.attempted)+" rate=48000 channels=1");
    s.last_result=result;
  }
  s.next+=std::chrono::milliseconds(10);
  if (now-s.next>std::chrono::milliseconds(100)) s.next=now+std::chrono::milliseconds(10);
}
}
