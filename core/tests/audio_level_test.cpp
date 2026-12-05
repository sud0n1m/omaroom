#include "audio_level.h"
#include "speaking_levels.h"
#include "mic_meter.h"
#include "zc/client.h"
#include <condition_variable>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void require(bool ok,const char* what) { if (!ok) throw std::runtime_error(what); }
bool near(float a,float b) { return std::abs(a-b)<0.0001f; }
void rms() {
  zc::detail::AudioRms meter;
  std::vector<int16_t> pcm(9600,16384); // 100 ms, stereo, half scale.
  std::vector<float> results;
  auto emit=[&](float value) { results.push_back(value); };
  meter.pcm16(reinterpret_cast<const char*>(pcm.data()),4000,48000,2,emit);
  require(results.empty(),"Partial windows must not emit");
  meter.pcm16(reinterpret_cast<const char*>(pcm.data())+4000,pcm.size()*2-4000,48000,2,emit);
  require(results.size()==1 && near(results[0],0.5f),"100 ms interleaved PCM RMS");
  std::fill(pcm.begin(),pcm.end(),-32768);
  meter.pcm16(reinterpret_cast<const char*>(pcm.data()),pcm.size()*2,48000,2,emit);
  require(results.size()==2 && results[1]==1,"Negative full scale");
  std::vector<float> sine(4800);
  for (size_t i=0;i<sine.size();++i) sine[i]=0.5f*std::sin(2*3.141592653589793*1000*i/48000);
  meter.floats(sine.data(),sine.size(),48000,1,emit);
  require(results.size()==3 && near(results.back(),std::sqrt(0.125f)),"Sine RMS/format reset");
  std::fill(sine.begin(),sine.end(),std::numeric_limits<float>::quiet_NaN());
  meter.floats(sine.data(),sine.size(),48000,1,emit);
  require(results.back()==0,"Non-finite samples sanitized");
  meter.pcm16(nullptr,999,0,0,emit);
  require(results.size()==4,"Invalid samples ignored");
}
void calibration() {
  const zc::detail::MeterScale scale;
  require(scale.map(-60)==0 && scale.map(-50)==0 && scale.map(-6)==1 && scale.map(0)==1,"dBFS endpoints/clamp");
  require(near(scale.map(-28),0.5f),"dBFS midpoint");
  zc::detail::AudioRms meter;
  std::vector<float> pcm(4800,0);
  pcm[0]=0.5f;
  auto consume=[&] { meter.floats(pcm.data(),pcm.size(),48000,1,[](float) {}); };
  consume();
  require(near(meter.reading().peak_db,zc::detail::dbfs(0.5f)),"Peak is independent of RMS");
  require(meter.reading().rms_db < -40,"Impulse RMS");
  pcm[0]=0;
  for (int i=0;i<3;++i) { consume(); require(meter.reading().peak_level>0.99f,"300 ms peak hold"); }
  consume(); require(meter.reading().peak_level==0 && meter.reading().rms_level==0,"Hold expires on silence");
}
void remote() {
  zc::detail::SpeakingLevels levels;
  const auto now=zc::detail::SpeakingLevels::Clock::now();
  levels.active({2,3});
  auto fallback=levels.sample(now);
  require(fallback[2]==0.6f && fallback[3]==0.6f,"All active speakers, not just first");
  std::vector<int16_t> pcm(4800,8192);
  levels.pcm(2,reinterpret_cast<const char*>(pcm.data()),pcm.size()*2,48000,1,now);
  require(near(levels.sample(now)[2],zc::detail::MeterScale{}.map(zc::detail::dbfs(0.25f))),"Raw RMS overrides activity fallback");
  std::fill(pcm.begin(),pcm.end(),0);
  levels.pcm(3,reinterpret_cast<const char*>(pcm.data()),pcm.size()*2,48000,1,now);
  require(levels.sample(now)[3]==0,"Raw silence overrides active indication");
  auto stale=levels.sample(now+std::chrono::milliseconds(301));
  require(stale[2]==0.6f && stale[3]==0.6f,"Stale raw returns to activity fallback");
  levels.use_raw(true);
  require(levels.sample(now+std::chrono::milliseconds(350))[2]==0,"Attached raw mode clears stale samples instead of faking loudness");
  require(levels.readings(now+std::chrono::milliseconds(350)).empty(),"Stale samples are not dBFS measurements");
  levels.use_raw(false);
  require(levels.sample(now+std::chrono::milliseconds(350))[2]==0.6f,"Unavailable raw restores activity fallback");
  levels.active({});
  const auto silence=levels.sample(now+std::chrono::milliseconds(400));
  require(silence.at(2)==0 && silence.at(3)==0,"Departed speakers reset to zero");
  levels.active({4});
  levels.pcm(4,reinterpret_cast<const char*>(pcm.data()),pcm.size()*2,48000,1,now);
  require(levels.sample(now)[4]==0,"Raw silence before revocation");
  levels.clear_raw();
  require(levels.sample(now)[4]==0.6f,"Revocation preserves activity fallback");
  levels.clear();
  require(levels.sample(now).at(4)==0,"Cleanup resets previously emitted levels");
  pcm[0]=16384;
  levels.pcm(5,reinterpret_cast<const char*>(pcm.data()),pcm.size()*2,48000,1,now);
  const auto reading=levels.sample_levels(now).at(5);
  require(reading.first<0.2f && reading.second>0.99f,"Remote RMS and peak share one coherent snapshot");
  require(levels.sample_levels(now+std::chrono::milliseconds(301)).at(5).second==0,"Stale peak clears with RMS");
}
struct Probe : zc::ClientEvents {
  std::mutex mutex; std::condition_variable changed;
  int prejoin=0,self=0,remote=0; bool ended=false,bad=false,self_muted=false;
  std::vector<float> self_levels;
  std::thread::id callback_thread;
  void on_state(zc::MeetingState state,const std::string&) override { std::lock_guard lock(mutex); ended=state==zc::MeetingState::Ended; changed.notify_all(); }
  void on_participants(const std::vector<zc::Participant>& people) override {
    std::lock_guard lock(mutex); for (const auto& p:people) if (p.is_self) self_muted=p.audio_muted;
  }
  void on_audio_level(zc::UserId id,float value) override {
    std::lock_guard lock(mutex);
    if (callback_thread==std::thread::id{}) callback_thread=std::this_thread::get_id();
    bad|=callback_thread!=std::this_thread::get_id() || !std::isfinite(value) || value<0 || value>1;
    if (value>0) { if (!id) ++prejoin; else if (id==1) { ++self; self_levels.push_back(value); } else ++remote; }
    changed.notify_all();
  }
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool,const std::string&) override {}
  void on_error(const std::string&) override { std::lock_guard lock(mutex); bad=true; }
  template<class F> bool wait(F test) { std::unique_lock lock(mutex); return changed.wait_for(lock,std::chrono::seconds(3),test); }
};
void fake() {
  Probe p; auto client=zc::make_fake_client(); client->set_events(&p);
  client->initialize_audio(); require(p.wait([&] { return p.prejoin>=3; }),"Prejoin self meter");
  zc::JoinParams params; params.meeting_number="123"; params.start_muted=true;
  client->start_meeting(params);
  require(p.wait([&] { return p.self>=6 && p.remote>=4; }),"Self and remote meters");
  { std::lock_guard lock(p.mutex);
    require(p.self_muted && !p.bad && p.self_levels.front()!=p.self_levels.back(),"Muted self still has changing input levels"); }
  client->leave(); require(p.wait([&] { return p.ended; }),"Leave");
  int count;
  { std::lock_guard lock(p.mutex); count=p.prejoin+p.self+p.remote; }
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  client->set_events(nullptr);
  require(count==p.prejoin+p.self+p.remote,"No nonzero levels after leave");
  // Construction/stop without start must never connect to PipeWire.
  zc::detail::MicMeter meter; meter.stop(); require(meter.level()==0,"Inactive microphone meter");
}
}
int main() {
  try { rms(); calibration(); remote(); fake(); std::cout << "Audio levels: RMS, fallback, stale/reset and muted fake self passed\n"; }
  catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
