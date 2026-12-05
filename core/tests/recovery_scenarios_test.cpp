#include "zc/client.h"
#include <cassert>
#include <condition_variable>
#include <mutex>
#include <chrono>
struct Events : zc::ClientEvents {
  std::mutex mutex;
  std::condition_variable wake;
  std::vector<zc::MeetingState> states;
  std::vector<std::string> details;
  void on_state(zc::MeetingState s,const std::string& d) override {
    std::lock_guard lock(mutex); states.push_back(s); details.push_back(d); wake.notify_all();
  }
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool,const std::string&) override {}
  void on_error(const std::string&) override { std::abort(); }
};
int main() {
  using S=zc::MeetingState;
  for (const auto* scenario:{"reconnect","reconnect-fail","waiting","locked"}) {
    Events events;
    auto client=zc::make_fake_client({scenario,40}); client->set_events(&events);
    zc::JoinParams parameters; parameters.meeting_number="123456789"; parameters.display_name="Recovery test";
    client->join(parameters);
    std::unique_lock lock(events.mutex);
    const bool ready=events.wake.wait_for(lock,std::chrono::seconds(3),[&] {
      return events.states.size()>=6 || events.states.back()==S::Failed;
    });
    assert(ready);
    if (std::string(scenario)=="reconnect") assert(events.states[3]==S::Reconnecting && events.states[4]==S::InMeeting);
    if (std::string(scenario)=="reconnect-fail") assert(events.states[3]==S::Reconnecting && events.states[4]==S::Failed);
    if (std::string(scenario)=="waiting") assert(events.states[3]==S::WaitingForHost && events.states[4]==S::InWaitingRoom && events.states[5]==S::InMeeting);
    if (std::string(scenario)=="locked") assert(events.details[3].find("locked")!=std::string::npos && events.details[4].find("unlocked")!=std::string::npos);
    lock.unlock(); client->set_events(nullptr);
  }
}
