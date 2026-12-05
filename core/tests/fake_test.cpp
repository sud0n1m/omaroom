#include "zc/client.h"
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <set>
#include <algorithm>

struct Probe : zc::ClientEvents, zc::FrameSink {
  zc::Client* client = nullptr;
  std::mutex mutex;
  std::condition_variable changed;
  std::thread::id callback_thread;
  bool wrong_thread = false, bad_frame = false, ai = false, ended = false;
  int video = 0, share = 0, chats = 0, stream_ends = 0;
  uint8_t first_y = 0; bool animated = false;
  std::set<zc::UserId> speakers;
  std::vector<zc::MeetingState> states;
  std::vector<std::pair<bool, std::string>> ai_details;
  bool request_ai = true;
  void thread_check() {
    if (callback_thread == std::thread::id{}) callback_thread = std::this_thread::get_id();
    wrong_thread |= callback_thread != std::this_thread::get_id();
  }
  void on_state(zc::MeetingState s, const std::string&) override {
    std::lock_guard lock(mutex); thread_check(); states.push_back(s);
    if (s == zc::MeetingState::InMeeting) {
      client->subscribe_video(2,640,360); client->subscribe_share(2);
      if (request_ai) client->enable_ai_companion();
      client->send_chat("test");
    }
    ended |= s == zc::MeetingState::Ended; changed.notify_all();
  }
  void on_participants(const std::vector<zc::Participant>& p) override {
    std::lock_guard lock(mutex); thread_check();
    if (!p.empty() && (p.size()!=4 || !p[0].is_self || !p[1].sharing)) bad_frame = true;
  }
  void on_active_speaker(zc::UserId id) override { std::lock_guard lock(mutex); thread_check(); speakers.insert(id); changed.notify_all(); }
  void on_chat(const zc::ChatMessage&) override { std::lock_guard lock(mutex); thread_check(); ++chats; changed.notify_all(); }
  void on_ai_companion(bool on, const std::string& d) override {
    std::lock_guard lock(mutex); thread_check(); ai |= on; ai_details.emplace_back(on, d); changed.notify_all();
  }
  void on_error(const std::string& e) override { std::cerr << e << '\n'; std::lock_guard lock(mutex); bad_frame = true; }
  void on_raw_recording_permission(bool granted,bool active) override {
    std::lock_guard lock(mutex); thread_check();
    const auto state=client->video_permission_state();
    bad_frame |= granted != (state==zc::VideoPermissionState::Granted) || active!=granted;
  }
  void on_frame(zc::UserId id, zc::StreamKind kind, const zc::Frame& f) override {
    std::lock_guard lock(mutex); thread_check();
    const bool s = kind == zc::StreamKind::Share;
    bad_frame |= id != 2 || f.width != (s ? 1280u : 640u) || f.height != (s ? 720u : 360u)
      || !f.y || !f.u || !f.v || f.y_stride != f.width || f.uv_stride != f.width/2;
    if (s) ++share; else { if (!video) first_y = f.y[0]; else animated |= first_y != f.y[0]; ++video; }
    changed.notify_all();
  }
  void on_stream_end(zc::UserId, zc::StreamKind) override { std::lock_guard lock(mutex); thread_check(); ++stream_ends; }
};
bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
// Every AI detail names the smart summary state and the SDKError; on only in Started.
bool ai_details_ok(const std::vector<std::pair<bool, std::string>>& details) {
  for (const auto& [on, d] : details)
    if (!d.starts_with("smart_summary state=") || !contains(d, " SDKError=") || on != contains(d, "state=Started ")) {
      std::cerr << "bad AI detail: " << d << '\n'; return false;
    }
  return true;
}
// Without enable_ai_companion() the fake reports its state and takes no action.
int status_only() {
  Probe p; p.request_ai = false; auto c = zc::make_fake_client(); p.client = c.get();
  c->set_events(&p); c->join({"123", "", "Test", ""});
  { std::unique_lock lock(p.mutex); if (!p.changed.wait_for(lock, std::chrono::seconds(3), [&] { return !p.ai_details.empty(); })) return 10; }
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  c->leave(); c->leave(); c->end_meeting_for_all();
  { std::unique_lock lock(p.mutex); if (!p.changed.wait_for(lock, std::chrono::seconds(2), [&] { return p.ended; })) return 11; }
  c->set_events(nullptr);
  const auto& d = p.ai_details;
  if (p.ai || d.size() != 2 || !ai_details_ok(d)) return 12;
  if (!contains(d[0].second, "state=SupportedButDisabled event=onSmartSummaryStateSupportedButDisabled call=none SDKError=none")
      || !contains(d[0].second, "no action: enable_ai_companion not requested")) return 13;
  if (!contains(d[1].second, "state=Unknown event=onMeetingStatusChanged")) return 14;
  return 0;
}
int main() {
  if (int r = status_only()) return r;
#ifdef ZC_TEST_NO_SDK
  if (zc::make_zoom_client({"unused", "unused"})) return 5;
#endif
  Probe p; auto c = zc::make_fake_client(); p.client = c.get();
  c->set_events(&p); c->set_frame_sink(&p); c->join({"123", "", "Test", ""});
  { std::unique_lock lock(p.mutex);
    if (!p.changed.wait_for(lock, std::chrono::seconds(6), [&] { return p.video>=40 && p.share>=40 && p.chats>=2 && p.speakers.size()>=2 && p.ai; })) return 1;
  }
  if (c->video_permission_state()!=zc::VideoPermissionState::Granted) return 6;
  c->request_video_permission();
  c->leave(); c->leave(); c->end_meeting_for_all();
  { std::unique_lock lock(p.mutex); if (!p.changed.wait_for(lock, std::chrono::seconds(2), [&] { return p.ended; })) return 2; }
  if (c->video_permission_state()!=zc::VideoPermissionState::Unavailable) return 7;
  c->leave(); // A late command after the terminal callback is also a no-op.
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  c->set_events(nullptr); c->set_frame_sink(nullptr);
  if (p.wrong_thread || p.bad_frame || !p.animated || p.stream_ends!=2 || p.callback_thread==std::this_thread::get_id()) return 3;
  {
    std::vector<std::string> want = {
      "state=SupportedButDisabled event=onSmartSummaryStateSupportedButDisabled call=none SDKError=none",
      "state=SupportedButDisabled event=enable_ai_companion call=EnableSmartSummary SDKError=0 (SDKERR_SUCCESS)",
      "state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted call=none",
      "state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted call=StartSmartSummary SDKError=0 (SDKERR_SUCCESS)",
      "state=Started event=onSmartSummaryStateStarted call=none SDKError=none",
      "state=Unknown event=onMeetingStatusChanged call=none"};
    if (!ai_details_ok(p.ai_details) || p.ai_details.size() != want.size()) return 8;
    for (size_t i = 0; i < want.size(); ++i) if (!contains(p.ai_details[i].second, want[i])) { std::cerr << p.ai_details[i].second << '\n'; return 9; }
  }
  if (p.states != std::vector{zc::MeetingState::Idle,zc::MeetingState::Connecting,zc::MeetingState::InMeeting,zc::MeetingState::Leaving,zc::MeetingState::Ended}) return 4;
  std::cout << "Fake: " << p.video << " video, " << p.share << " share frames; animation, callbacks, chat, AI smart summary flow and status-only, speaker rotation, leave passed\n";
}
