#include "zc/client.h"
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
using namespace std::chrono_literals;
struct Probe : zc::ClientEvents, zc::FrameSink {
  void on_state(zc::MeetingState,const std::string&) override {}
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool,const std::string&) override {}
  void on_error(const std::string&) override { assert(false); }
  std::mutex mutex;
  std::condition_variable changed;
  std::map<zc::UserId,unsigned> frames;
  std::string logs;
  void on_frame(zc::UserId id,zc::StreamKind,const zc::Frame&) override {
    std::lock_guard lock(mutex); ++frames[id]; changed.notify_all();
  }
  void on_stream_end(zc::UserId,zc::StreamKind) override {}
  void on_diagnostic(const std::string& s) override {
    std::lock_guard lock(mutex); logs+=s+'\n'; changed.notify_all();
  }
};
int main() {
  setenv("OMAROOM_PERF_SCENARIO","eleven",1);
  Probe probe;
  auto client=zc::make_fake_client();
  client->set_events(&probe); client->set_frame_sink(&probe);
  client->join({"123","","Test",""});
  const auto ready=std::chrono::steady_clock::now()+2s;
  while (client->state()!=zc::MeetingState::InMeeting && std::chrono::steady_clock::now()<ready)
    std::this_thread::sleep_for(10ms);
  assert(client->state()==zc::MeetingState::InMeeting);
  // Cold subscriptions: the rejected users have no old frames to hide failure.
  client->subscribe_video(2,1920,1080);
  client->subscribe_video(3,1920,1080); // capped: single high-resolution slot
  for (unsigned id=4;id<=11;++id) client->subscribe_video(id,640,360);
  {
    std::unique_lock lock(probe.mutex);
    assert(probe.changed.wait_for(lock,2s,[&] { return probe.frames.size()==10; }));
    assert(probe.logs.find("user=2 effective=1080")!=std::string::npos);
    assert(probe.logs.find("user=3 effective=360")!=std::string::npos);
    assert(probe.logs.find("WRONG_USAGE")!=std::string::npos);
    assert(probe.logs.find("effective=180 retries=2")!=std::string::npos);
  }
  // Cancelling demand removes its retry state; no late resurrection.
  client->unsubscribe_video(11);
  client->subscribe_video(11,640,360); // capacity failure, retry pending
  client->unsubscribe_video(11);
  client->set_frame_sink(&probe); // synchronous command barrier
  std::string cancelled;
  { std::lock_guard lock(probe.mutex); cancelled=probe.logs; }
  std::this_thread::sleep_for(350ms);
  { std::lock_guard lock(probe.mutex); assert(probe.logs==cancelled); }
  client->set_frame_sink(nullptr); client->set_events(nullptr);
  client->leave();
}
