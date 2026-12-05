#include "engine_computer_sound.h"
#include <vector>
#include <stdexcept>
#include <algorithm>
using namespace ZOOM_SDK_NAMESPACE;
void require(bool b) { if (!b) throw std::runtime_error("engine sound call ordering"); }
struct Share {
  std::vector<std::string> calls;
  bool enabled=false,during=false; AudioShareMode mode=AudioShareMode_Mono;
  SDKError mode_result=SDKERR_SUCCESS,enable_result=SDKERR_SUCCESS;
  SDKError GetAudioShareMode(AudioShareMode& m) { calls.push_back("get-mode"); m=mode; return mode_result; }
  SDKError SetAudioShareMode(AudioShareMode m) { calls.push_back("mode"+std::to_string(m)); mode=m; return SDKERR_SUCCESS; }
  bool IsEnableShareComputerSoundOn() { calls.push_back("get-enable"); return enabled; }
  bool IsEnableShareComputerSoundOnWhenSharing() { calls.push_back("get-during"); return during; }
  SDKError EnableShareComputerSound(bool b) { calls.push_back("enable"+std::to_string(b)); if (enable_result==SDKERR_SUCCESS) enabled=b; return enable_result; }
  bool IsSupportShareWithComputerSound(ShareType t) { calls.push_back("support"+std::to_string(t)); return false; }
  bool IsCurrentSharingSupportShareWithComputerSound() { calls.push_back("current"); return false; }
  SDKError EnableShareComputerSoundWhenSharing(bool b) { calls.push_back("during"+std::to_string(b)); during=b; return SDKERR_SUCCESS; }
};
struct Raw {
  Share& share; SDKError result=SDKERR_SUCCESS;
  SDKError setExternalShareSource(int* screen,void* audio) {
    require(screen && !audio); share.calls.push_back("register-null-audio"); return result;
  }
};
int main() {
  auto log=[](std::string) {};
  Share s; Raw raw{s}; int screen=0; zc::detail::EngineComputerSound engine;
  require(zc::detail::start_engine_picture(engine,&s,&raw,&screen,log)==SDKERR_SUCCESS);
  std::vector<std::string> expected={"get-mode","get-enable","get-during","mode1","enable1","get-enable"};
  for (int i=SHARE_TYPE_UNKNOWN;i<=SHARE_TYPE_COMPUTER_AUDIO;++i) expected.push_back("support"+std::to_string(i));
  expected.push_back("register-null-audio"); require(s.calls==expected);
  engine.sending(&s,log); expected.insert(expected.end(),{"current","get-during","during1","get-during"});
  require(s.calls==expected); engine.sending(&s,log); require(s.calls==expected);
  engine.restore(&s,log); expected.insert(expected.end(),{"during0","get-during","enable0","get-enable","mode0","get-mode"});
  require(s.calls==expected && !s.enabled && !s.during && s.mode==AudioShareMode_Mono);
  engine.restore(&s,log); require(s.calls==expected); // idempotent cleanup
  // Preserve true settings; don't toggle during-share if already enabled.
  s.calls.clear(); s.enabled=s.during=true; s.mode=AudioShareMode_Stereo;
  engine.prepare(&s,log); engine.sending(&s,log); engine.restore(&s,log);
  require(s.enabled && s.during && s.mode==AudioShareMode_Stereo);
  require(std::find(s.calls.begin(),s.calls.end(),"during1")!=s.calls.end()); // restore only
  require(std::count(s.calls.begin(),s.calls.end(),"during1")==1);
  // Failed initial getter never fabricates a previous mode; failures are logged,
  // registration proceeds for this diagnostic probe, cleanup still restores enable.
  s.calls.clear(); s.mode_result=SDKERR_WRONG_USAGE; s.enable_result=SDKERR_INVALID_PARAMETER;
  std::vector<std::string> logs; auto record=[&](std::string d) { logs.push_back(d); };
  raw.result=SDKERR_INVALID_PARAMETER;
  require(zc::detail::start_engine_picture(engine,&s,&raw,&screen,record)==SDKERR_INVALID_PARAMETER);
  engine.restore(&s,record); // failed start/no send-begin
  require(std::count(s.calls.begin(),s.calls.end(),"mode1")==1);
  require(std::find(s.calls.begin(),s.calls.end(),"during1")==s.calls.end());
  require(std::any_of(logs.begin(),logs.end(),[](auto& l) { return l.find("SDKError=3")!=std::string::npos; }));
  require(std::any_of(logs.begin(),logs.end(),[](auto& l) { return l.find("initial GetAudioShareMode failed")!=std::string::npos; }));
}
