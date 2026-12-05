#include "virtual_audio_mic.h"
#include "virtual_mic_settings.h"
#include "music_settings.h"
#include "computer_audio_probe.h"
#include "noise_settings.h"
#include "rawdata/rawdata_audio_helper_interface.h"
#include "rawdata/zoom_rawdata_api.h"
#include <chrono>
#include <algorithm>
#include <stdexcept>
#include <source_location>
#include <thread>
#include <vector>
using namespace ZOOM_SDK_NAMESPACE;
namespace {
void require(bool ok,const std::source_location where=std::source_location::current()) {
  if (!ok) throw std::runtime_error("virtual mic lifecycle failed at line "+std::to_string(where.line()));
}
struct CountedSource final : zc::AudioSource {
  unsigned frames=0;
  std::shared_ptr<zc::AudioSource> tone=zc::make_mic_tone();
  void render(uint64_t first,zc::AudioBlock& pcm) override { ++frames; tone->render(first,pcm); }
};
struct Sender final : IZoomSDKAudioRawDataSender {
  unsigned calls=0; SDKError result=SDKERR_SUCCESS;
  SDKError send(char* data,unsigned length,int rate,ZoomSDKAudioChannel channel) override {
    require(data && length==960 && rate==48000 && channel==ZoomSDKAudioChannel_Mono);
    ++calls; return result;
  }
} sender;
struct Helper final : IZoomSDKAudioRawDataHelper {
  IZoomSDKVirtualAudioMicEvent* mic=nullptr;
  unsigned attached=0, detached=0;
  SDKError result=SDKERR_SUCCESS;
  SDKError subscribe(IZoomSDKAudioRawDataDelegate*,bool) override { return SDKERR_WRONG_USAGE; }
  SDKError unSubscribe() override { return SDKERR_WRONG_USAGE; }
  SDKError setExternalAudioSource(IZoomSDKVirtualAudioMicEvent* value) override {
    if (value) { ++attached; if (result!=SDKERR_SUCCESS) return result;
      mic=value; mic->onMicInitialize(&sender);
    } else { ++detached; if (mic) { mic->onMicStopSend(); mic->onMicUninitialized(); } mic=nullptr; }
    return SDKERR_SUCCESS;
  }
} helper;
}
namespace ZOOM_SDK_NAMESPACE {
extern "C" IZoomSDKAudioRawDataHelper* GetAudioRawdataHelper() { return &helper; }
}
int main() {
  std::vector<std::string> logs;
  struct Settings {
    std::vector<int> calls;
    SDKError original_result=SDKERR_SUCCESS;
    SDKError SetSuppressBackgroundNoiseLevel(Suppress_Background_Noise_Level level) {
      require(level!=Suppress_BGNoise_Level_None); calls.push_back(10+int(level)); return SDKERR_SUCCESS;
    }
    SDKError EnableAutoAdjustMic(bool on) { require(!on); calls.push_back(2); return SDKERR_SUCCESS; }
    SDKError EnableMicOriginalInput(bool on) { require(on); calls.push_back(3); return original_result; }
    SDKError DisableEchoCancellation(bool disabled) { require(disabled); calls.push_back(4); return SDKERR_SUCCESS; }
  } settings;
  auto log=[&](std::string value) { logs.push_back(value); };
  zc::detail::configure_virtual_mic(&settings,log);
  require(settings.calls==std::vector<int>({2,3,4}));
  settings.calls.clear();
  require(zc::detail::apply_noise_preference(&settings,0)==SDKERR_SUCCESS);
  for (int level=1;level<=4;++level) require(zc::detail::apply_noise_preference(&settings,level)==SDKERR_SUCCESS);
  require(settings.calls==std::vector<int>({3,11,12,13,14}));
  require(zc::detail::apply_noise_preference(&settings,5)==SDKERR_INVALID_PARAMETER);
  settings.calls.clear(); settings.original_result=SDKERR_NO_IMPL;
  zc::detail::configure_virtual_mic(&settings,log);
  require(settings.calls==std::vector<int>({2,3}));
  require(logs.back().find("skipped")!=std::string::npos);
  require(zc::detail::apply_noise_preference(&settings,0)==SDKERR_NO_IMPL);
  struct Restorable {
    bool automatic=true,echo=false,original=false;
    bool IsAutoAdjustMicEnabled() { return automatic; }
    bool IsEchoCancellationDisabled() { return echo; }
    SDKError EnableAutoAdjustMic(bool v) { automatic=v; return SDKERR_SUCCESS; }
    SDKError EnableMicOriginalInput(bool v) { original=v; return SDKERR_SUCCESS; }
    SDKError DisableEchoCancellation(bool v) { echo=v; return SDKERR_SUCCESS; }
  } restorable;
  zc::detail::MusicSettings music;
  music.update(&restorable,true,false,log);
  require(!restorable.automatic && restorable.echo && restorable.original);
  music.update(&restorable,false,false,log);
  require(restorable.automatic && !restorable.echo && !restorable.original);
  struct WithoutComputerAudio {} without;
  require(zc::detail::start_computer_audio_probe(&without,log)==SDKERR_NO_IMPL);
  struct WithComputerAudio { SDKError StartSharePureComputerAudio() { return SDKERR_INVALID_PARAMETER; } } with;
  require(zc::detail::start_computer_audio_probe(&with,log)==SDKERR_INVALID_PARAMETER);
  logs.clear();
  zc::detail::VirtualAudioMic mic([&](std::string d) { logs.push_back(d); });
  mic.attach(); require(helper.attached==0);
  auto source=std::make_shared<CountedSource>();
  mic.source(source);
  helper.result=SDKERR_WRONG_USAGE; mic.attach(); mic.tick(); require(!sender.calls);
  helper.result=SDKERR_SUCCESS; mic.attach(); mic.attach(); require(helper.attached==2);
  mic.tick(); require(!mic.started()); require(!sender.calls && !source->frames); // initialized is not permission to send
  helper.mic->onMicStartSend(); mic.tick(); require(sender.calls==1 && mic.started() && mic.sending());
  mic.tick(); require(sender.calls==1); // pacing prevents a busy-loop burst
  helper.mic->onMicStopSend(); std::this_thread::sleep_for(std::chrono::milliseconds(11));
  mic.tick(); require(sender.calls==1);
  helper.mic->onMicStartSend(); sender.result=SDKERR_INVALID_PARAMETER; mic.tick(); require(sender.calls==2);
  require(!mic.sending() && mic.error().find("SDKError=")!=std::string::npos);
  require(logs.back().find("send SDKError="+std::to_string(SDKERR_INVALID_PARAMETER)+" sent=1 attempted=2")!=std::string::npos);
  helper.mic->onMicUninitialized(); mic.tick(); require(sender.calls==2);
  mic.stop(); mic.stop(); require(helper.detached==1);
  // Rejoin retains source; a new sender still needs start permission.
  mic.attach(); mic.tick(); require(sender.calls==2);
  helper.mic->onMicStartSend(); sender.result=SDKERR_SUCCESS; mic.tick(); require(sender.calls==3);
  require(source->frames==3);
  require(std::count(logs.begin(),logs.end(),"virtual mic tone streaming")==1);
  mic.source(nullptr); mic.attach(); mic.tick(); require(sender.calls==3 && helper.detached==2 && source->frames==3);
}
