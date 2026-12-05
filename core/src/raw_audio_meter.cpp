#include "raw_audio_meter.h"
#include "zoom_sdk_raw_data_def.h"
#include "rawdata/rawdata_audio_helper_interface.h"
#include "rawdata/zoom_rawdata_api.h"
#include <atomic>
namespace zc::detail {
using namespace ZOOM_SDK_NAMESPACE;
namespace {
const char* error_name(SDKError error) {
  switch (error) {
    case SDKERR_UNINITIALIZE: return "SDKERR_UNINITIALIZE";
    case SDKERR_INTERNAL_ERROR: return "SDKERR_INTERNAL_ERROR";
    case SDKERR_SERVICE_FAILED: return "SDKERR_SERVICE_FAILED";
    case SDKERR_WRONG_USAGE: return "SDKERR_WRONG_USAGE";
    case SDKERR_NO_PERMISSION: return "SDKERR_NO_PERMISSION";
    case SDKERR_INVALID_PARAMETER: return "SDKERR_INVALID_PARAMETER";
    default: return "SDK error";
  }
}
}
struct RawAudioMeter::Impl final : IZoomSDKAudioRawDataDelegate {
  explicit Impl(SpeakingLevels& target):levels(target) {}
  SpeakingLevels& levels;
  IZoomSDKAudioRawDataHelper* helper=nullptr;
  std::atomic<bool> enabled{false}, received{false};
  Time retry{};
  bool retryable=true;
  std::string last, failure;
  void onMixedAudioRawDataReceived(AudioRawData*) override {}
  void onShareAudioRawDataReceived(AudioRawData*,uint32_t) override {}
  void onOneWayInterpreterAudioRawDataReceived(AudioRawData*,const zchar_t*) override {}
  void onOneWayAudioRawDataReceived(AudioRawData* data,uint32_t id) override {
    if (enabled && data && data->GetBuffer() && data->GetBufferLen()) {
      levels.pcm(id,data->GetBuffer(),data->GetBufferLen(),data->GetSampleRate(),data->GetChannelNum());
      received=true;
    }
  }
  void detach() {
    enabled=false;
    if (helper) { helper->unSubscribe(); helper=nullptr; }
    received=false; retry={}; retryable=true;
    levels.use_raw(false);
    levels.clear_raw();
  }
  std::string note(std::string value) {
    if (last==value) return {};
    last=value; return value;
  }
};
RawAudioMeter::RawAudioMeter():impl_(std::make_unique<Impl>(levels)) {}
RawAudioMeter::~RawAudioMeter() { stop(); }
std::string RawAudioMeter::update(bool recording,bool voip,const std::string& reason,Time now) {
  auto& p=*impl_;
  if (!recording || !voip) {
    p.detach();
    return p.note(!recording?
      "Raw audio meter unavailable; using active audio fallback: "+reason:
      "Raw audio meter pending: waiting for joined VoIP audio");
  }
  if (p.helper) return p.note(p.received?
    "Raw audio meter receiving per-user PCM (100 ms RMS)":
    "Raw audio meter subscribed to per-user PCM; awaiting samples");
  if (!p.retryable || now<p.retry) return {};
  p.retry=now+std::chrono::seconds(1);
  auto* helper=GetAudioRawdataHelper();
  if (!helper) p.failure="GetAudioRawdataHelper returned null (retrying)";
  else {
    p.enabled=true;
    const auto result=helper->subscribe(&p, false); // false is interpreters, NOT mixed vs one-way.
    if (result==SDKERR_SUCCESS) {
      p.helper=helper;
      levels.use_raw(true);
      return p.note("Raw audio meter subscribed to per-user PCM; awaiting samples");
    }
    p.enabled=false;
    // Initialization/audio readiness can lag the callbacks. Permission/usage
    // errors wait for the next recording or audio lifecycle change.
    p.retryable=result==SDKERR_UNINITIALIZE || result==SDKERR_INTERNAL_ERROR ||
                result==SDKERR_SERVICE_FAILED || result==SDKERR_WRONG_USAGE;
    p.failure="GetAudioRawdataHelper.subscribe SDKError="+std::to_string(static_cast<int>(result))+" ("+error_name(result)+")"+
      (p.retryable?" (retrying after audio readiness)":" (waiting for recording/audio state change)");
  }
  return p.note("Raw audio meter unavailable; using active audio fallback: "+p.failure);
}
void RawAudioMeter::stop() {
  impl_->detach();
  impl_->last.clear();
}
}
