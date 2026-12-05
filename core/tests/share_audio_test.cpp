#include "app_audio_tap.h"
#include "zc/client.h"
#include <cassert>
#include <condition_variable>
#include <mutex>
#include <chrono>
#include <iostream>
#include <unistd.h>
using namespace zc;
struct Events : ClientEvents {
  std::mutex mutex; std::condition_variable cv;
  MeetingState meeting=MeetingState::Idle; ShareState sharing=ShareState::Idle;
  ShareAudioState sound; std::vector<AudioApp> apps;
  void on_state(MeetingState s,const std::string&) override { std::lock_guard l(mutex); meeting=s; cv.notify_all(); }
  void on_share_state(ShareState s,const std::string&) override { std::lock_guard l(mutex); sharing=s; cv.notify_all(); }
  void on_share_audio_state(const ShareAudioState& s) override { std::lock_guard l(mutex); sound=s; cv.notify_all(); }
  void on_audio_apps(const std::vector<AudioApp>& a) override { std::lock_guard l(mutex); apps=a; cv.notify_all(); }
  void on_participants(const std::vector<Participant>&) override {}
  void on_active_speaker(UserId) override {}
  void on_chat(const ChatMessage&) override {}
  void on_ai_companion(bool,const std::string&) override {}
  void on_error(const std::string& e) override { std::cerr<<e<<'\n'; assert(false); }
  template<class F> void wait(F f) { std::unique_lock l(mutex); assert(cv.wait_for(l,std::chrono::seconds(3),f)); }
};
int main() {
  using namespace zc::detail;
  AppAudioIdentity spotify{100,"1234","Spotify","spotify","200","Song"};
  const auto key=audio_app_key(spotify);
  assert(include_audio_app(spotify,getpid()));
  auto unknown=spotify; unknown.pid.clear(); assert(!include_audio_app(unknown,getpid()));
  assert(follow_audio_node(spotify,getpid(),{key}));
  assert(should_tap_audio_node(spotify,getpid(),true,{})); // open sheet meters every app
  assert(!should_tap_audio_node(spotify,getpid(),false,{})); // silent share holds no taps
  assert(should_tap_audio_node(spotify,getpid(),false,{key}));
  assert(!should_tap_audio_node(spotify,getpid(),false,{"other"}));
  assert(should_tap_audio_node(spotify,getpid(),true,{"other"})); // reopen restores meters
  auto own=spotify; own.pid=std::to_string(getpid());
  assert(!should_tap_audio_node(own,getpid(),true,{key}));
  assert(!should_tap_audio_node(unknown,getpid(),true,{key}));
  auto no_target=spotify; no_target.serial.clear();
  assert(!should_tap_audio_node(no_target,getpid(),true,{key}));
  auto next=spotify; next.node=101; next.serial="1235";
  assert(follow_audio_node(next,getpid(),{key})); // simultaneous/replacement stream
  assert(should_tap_audio_node(next,getpid(),false,{key}));
  next.pid="201"; assert(follow_audio_node(next,getpid(),{key})); // app restart
  next.pid=std::to_string(getpid()); assert(!include_audio_app(next,getpid()));
  // The official Zoom application has the same name; never exclude by name.
  next.name="ZOOM VoiceEngine"; next.pid="999999"; assert(include_audio_app(next,getpid()));
  assert(!follow_audio_node(spotify,getpid(),{"other"}));
  ShareAudioBlock a{},b{};
  for (size_t i=0;i<a.size();i+=2) { a[i]=20000; a[i+1]=-20000; b[i]=20000; b[i+1]=-20000; }
  ShareMixer mixer; mixer.add(a); mixer.add(b);
  auto mixed=mixer.finish(0); assert(mixed[0]==32767 && mixed[1]==-32768);
  auto reduced=mixer.finish(-6.0206f); assert(reduced[0]==20000 && reduced[1]==-20000);
  b[0]=-20000; b[1]=20000;
  ShareMixer cancellation; cancellation.add(a); cancellation.add(b);
  assert(cancellation.finish(0)[0]==0 && cancellation.finish(0)[1]==0);
  ShareRing ring;
  assert(ring.read()==ShareAudioBlock{});
  for (int i=0;i<8;++i) ring.push(a);
  assert(ring.size()==2880); // 60 ms hard cap
  auto r=ring.read(); assert(r[0]==20000 && r[1]==-20000 && ring.size()==2399);
  ring.clear(); ring.push(a); r=ring.read();
  assert(r[0]==0 && r[1]==0 && r[2]==20000 && r[3]==-20000 && ring.size()==1);
  ring.clear(); assert(ring.read()==ShareAudioBlock{});
  assert(clip_share_sample(1.7f)==2 && clip_share_sample(-1.7f)==-2);
  Events ev; auto c=make_fake_client(); c->set_events(&ev);
  c->watch_audio_apps(true); ev.wait([&]{return ev.apps.size()==3;});
  c->set_share_sound({"spotify:Spotify"}); // before share
  JoinParams params; params.meeting_number="123456789"; params.display_name="Share sound test"; params.start_muted=false; c->join(params); ev.wait([&]{return ev.meeting==MeetingState::InMeeting;});
  c->start_share_audio(); ev.wait([&]{return ev.sound.sending && ev.sound.left>0;});
  c->set_share_sound({"slack:Slack"}); ev.wait([&]{return ev.sound.apps==std::vector<std::string>{"slack:Slack"} && ev.sound.left==0;});
  assert(c->share_state()==ShareState::Idle);
  c->set_share_audio_level(12); ev.wait([&]{return ev.sound.gain_db==12;});
  assert(ev.sound.left==0); // positive gain does not turn digital silence into sound
  c->set_share_audio_level(0);
  c->set_share_sound({"spotify:Spotify","chromium:Chromium"});
  ev.wait([&]{return ev.sound.apps.size()==2 && ev.sound.left>0;});
  c->set_share_audio_level(-12); ev.wait([&]{return ev.sound.gain_db==-12;});
  c->set_share_sound({"gone"}); ev.wait([&]{return ev.sound.missing;});
  c->set_share_sound({}); ev.wait([&]{return !ev.sound.sending && ev.sound.apps.empty();});
  assert(c->share_state()==ShareState::Idle);
  assert(c->share_sound_through_mic());
  c->set_share_sound({"spotify:Spotify"}); ev.wait([&]{return ev.sound.sending;});
  c->set_mic_muted(true); ev.wait([&]{return ev.sound.muted && !ev.sound.sending && ev.sound.left==0;});
  c->set_share_sound({}); ev.wait([&]{return ev.sound.apps.empty() && ev.sound.retained_mic;});
  c->stop_share(); ev.wait([&]{return ev.sharing==ShareState::Idle;});
  c->set_events(nullptr);
  Events failure; auto failing=make_fake_client({"share-audio-failure"}); failing->set_events(&failure);
  failing->join(params); failure.wait([&]{return failure.meeting==MeetingState::InMeeting;});
  failing->set_share_sound({"spotify:Spotify"});
  failure.wait([&]{return failure.sound.error.find("SDKError=3")!=std::string::npos;});
  assert(!failure.sound.sending); failing->set_events(nullptr);
  std::cout<<"share audio identity, mix, fake pre/live selection and stop passed\n";
}
