// A local-recording join token (JoinParams::app_privilege_token) lets a
// non-host receive remote raw video at join without asking the host. The
// fake models Zoom's documented behaviour; the SDK path passes the token in
// JoinParam4WithoutLogin::app_privilege_token.
#include "zc/client.h"
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <set>
#include <thread>
using namespace std::chrono_literals;
struct Probe : zc::ClientEvents, zc::FrameSink {
  std::mutex mutex; std::condition_variable changed;
  zc::MeetingState state=zc::MeetingState::Idle;
  bool granted=false, reported=false;
  std::set<zc::UserId> remote;
  void on_state(zc::MeetingState s, const std::string&) override { std::lock_guard l(mutex); state=s; changed.notify_all(); }
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool, const std::string&) override {}
  void on_error(const std::string&) override {}
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_raw_recording_permission(bool g, bool) override { std::lock_guard l(mutex); granted=g; reported=true; }
  void on_frame(zc::UserId id, zc::StreamKind kind, const zc::Frame&) override {
    if (kind==zc::StreamKind::Video && id!=1) { std::lock_guard l(mutex); remote.insert(id); changed.notify_all(); }
  }
  void on_stream_end(zc::UserId, zc::StreamKind) override {}
};
static void run(bool token) {
  auto client=zc::make_fake_client({"nonhost"});
  Probe probe;
  client->set_events(&probe); client->set_frame_sink(&probe);
  zc::JoinParams p; p.meeting_number="123456789"; p.display_name="Guest";
  if (token) p.app_privilege_token="dummy-recording-token";
  client->join(p);
  { std::unique_lock l(probe.mutex); assert(probe.changed.wait_for(l,3s,[&]{ return probe.state==zc::MeetingState::InMeeting; })); }
  client->subscribe_video(2,640,360);
  std::unique_lock l(probe.mutex);
  const bool frames=probe.changed.wait_for(l,1500ms,[&]{ return !probe.remote.empty(); });
  std::printf("token=%d granted=%d remote frames=%d\n",token,probe.granted,frames);
  assert(probe.reported);
  assert(probe.granted==token);
  assert(frames==token);  // without a token remote video waits for the host
  l.unlock();
  client->set_frame_sink(nullptr); client->set_events(nullptr);
}
int main() { run(false); run(true); }
