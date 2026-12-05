#include "raw_audio_meter.h"
#include "sdk_audio_setup.h"
#include "meeting_service_interface.h"
#include "zoom_sdk_raw_data_def.h"
#include "rawdata/rawdata_audio_helper_interface.h"
#include "rawdata/zoom_rawdata_api.h"
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace ZOOM_SDK_NAMESPACE;
namespace {
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
struct PCM final : AudioRawData {
  std::vector<int16_t> samples=std::vector<int16_t>(4800,8192);
  bool CanAddRef() override { return false; }
  bool AddRef() override { return false; }
  int Release() override { return 0; }
  char* GetBuffer() override { return reinterpret_cast<char*>(samples.data()); }
  unsigned GetBufferLen() override { return static_cast<unsigned>(samples.size()*2); }
  unsigned GetSampleRate() override { return 48000; }
  unsigned GetChannelNum() override { return 1; }
  unsigned long long GetTimeStamp() override { return 0; }
};
struct Helper final : IZoomSDKAudioRawDataHelper {
  IZoomSDKAudioRawDataDelegate* delegate=nullptr;
  SDKError result=SDKERR_INTERNAL_ERROR;
  int subscriptions=0, stops=0;
  SDKError subscribe(IZoomSDKAudioRawDataDelegate* value,bool interpreters) override {
    require(!interpreters,"One-way audio does not require interpreter mode");
    ++subscriptions; delegate=value; return result;
  }
  SDKError unSubscribe() override { ++stops; return SDKERR_SUCCESS; }
  SDKError setExternalAudioSource(IZoomSDKVirtualAudioMicEvent*) override { return SDKERR_WRONG_USAGE; }
} helper;
bool available=true;
int lookups=0;
}
namespace ZOOM_SDK_NAMESPACE {
extern "C" IZoomSDKAudioRawDataHelper* GetAudioRawdataHelper() { ++lookups; return available?&helper:nullptr; }
}
int main() {
  try {
    struct Settings {
      bool mute=false, connected=false;
      SDKError mute_result=SDKERR_SUCCESS;
      SDKError EnableAlwaysMuteMicWhenJoinVoip(bool value) { mute=value; return mute_result; }
      SDKError EnableAutoJoinAudio(bool value) { connected=value; return SDKERR_SUCCESS; }
    } settings;
    JoinParam join{}; join.userType=SDK_UT_WITHOUT_LOGIN;
    StartParam start{}; start.userType=SDK_UT_WITHOUT_LOGIN;
    require(zc::detail::prepare_meeting_audio(join.param.withoutloginuserJoin,&settings,true)==SDKERR_SUCCESS &&
      !join.param.withoutloginuserJoin.isAudioOff && settings.mute && settings.connected,"Muted Join connects audio with initial mic mute");
    require(zc::detail::prepare_meeting_audio(start.param.withoutloginStart,&settings,true)==SDKERR_SUCCESS &&
      !start.param.withoutloginStart.isAudioOff && settings.mute,"Muted Start connects audio with initial mic mute");
    require(zc::detail::prepare_meeting_audio(start.param.withoutloginStart,&settings,false)==SDKERR_SUCCESS &&
      !settings.mute && !start.param.withoutloginStart.isAudioOff,"Unmuted Start still connects audio");
    settings.mute_result=SDKERR_INTERNAL_ERROR; settings.connected=false;
    require(zc::detail::prepare_meeting_audio(join.param.withoutloginuserJoin,&settings,true)==SDKERR_INTERNAL_ERROR &&
      !settings.connected,"Failed mute configuration must not connect/transmit audio");
    using namespace std::chrono_literals;
    zc::detail::RawAudioMeter meter;
    auto now=zc::detail::SpeakingLevels::Clock::now();
    require(meter.update(false,true,"CanStartRawRecording SDKError=12",now).find("SDKError=12")!=std::string::npos,"Permission reason preserved");
    require(meter.update(false,true,"CanStartRawRecording SDKError=12",now).empty(),"Permission logged once");
    require(!meter.update(true,false,"",now).empty() && lookups==0,"Wait for StartRawRecording AND audio join");
    require(meter.update(true,false,"",now).empty(),"Pending audio logged once");
    available=false;
    require(meter.update(true,true,"",now).find("returned null")!=std::string::npos,"Null helper reported");
    require(meter.update(true,true,"",now+100ms).empty() && lookups==1,"Retry throttled");
    available=true;
    require(meter.update(true,true,"",now+1s).find("SDKError=15")!=std::string::npos,"Exact failed subscribe result");
    require(meter.update(true,true,"",now+2s).empty() && helper.subscriptions==2,"Retry without repeated reason log");
    helper.result=SDKERR_SUCCESS;
    require(meter.update(true,true,"",now+3s).find("subscribed")!=std::string::npos,"Recovers after deferred SDK readiness");
    require(meter.update(true,true,"",now+4s).empty() && helper.subscriptions==3,"No duplicate subscription");
    meter.levels.active({2,3});
    require(meter.levels.sample()[2]==0,"Attached raw mode never fabricates activity loudness");
    PCM pcm;
    helper.delegate->onMixedAudioRawDataReceived(&pcm);
    helper.delegate->onShareAudioRawDataReceived(&pcm,9);
    require(meter.levels.readings().empty(),"Mixed/share samples cannot masquerade as participants");
    helper.delegate->onOneWayAudioRawDataReceived(&pcm,2);
    std::fill(pcm.samples.begin(),pcm.samples.end(),4096);
    helper.delegate->onOneWayAudioRawDataReceived(&pcm,3);
    auto measured=meter.levels.readings();
    require(std::abs(measured.at(2).rms_db+12.0412f)<0.001f && std::abs(measured.at(3).rms_db+18.0618f)<0.001f,"Independent unclipped per-user RMS");
    require(meter.update(true,true,"",now+4s).find("receiving per-user PCM")!=std::string::npos,"Confirm actual delivery once");
    require(meter.update(true,true,"",now+4s).empty(),"No per-tick delivery diagnostic");
    require(meter.levels.sample(now+5s)[2]==0 && meter.levels.readings(now+5s).empty(),"Stale raw becomes zero, never 0.6 or stale dBFS");
    require(meter.update(false,true,"recording privilege revoked",now+5s).find("revoked")!=std::string::npos && helper.stops==1,"Revocation unsubscribes");
    helper.delegate->onOneWayAudioRawDataReceived(&pcm,2);
    require(meter.levels.readings().empty() && meter.levels.sample()[2]==0.6f,"Late PCM ignored; unavailable mode retains activity fallback");
    require(!meter.update(true,true,"",now+6s).empty() && helper.subscriptions==4,"Regrant resubscribes");
    meter.stop(); meter.stop();
    require(helper.stops==2,"Repeated stop unsubscribes once");
    require(!meter.update(false,true,"recording privilege revoked",now+7s).empty(),"New session reports even the previous reason");
    require(meter.update(false,true,"recording privilege revoked",now+7s).empty(),"New session reason still logged once");
    std::cout << "Raw audio: readiness, retries, delegate PCM, measured RMS and revocation passed\n";
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
