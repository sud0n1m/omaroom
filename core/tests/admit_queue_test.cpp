#include "admit_queue.h"
#include "zc/client.h"
#include <cassert>
#include <condition_variable>
#include <mutex>
#include <set>
#include <string>
using namespace std::chrono_literals;
using Queue=zc::detail::AdmitQueue;
struct Probe : zc::ClientEvents {
  void on_state(zc::MeetingState, const std::string&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool, const std::string&) override {}
  void on_error(const std::string&) override { assert(false); }
  std::mutex mutex;
  std::condition_variable changed;
  std::set<unsigned> admitted;
  unsigned attempts=0, limited=0;
  size_t waiting_count=0;
  zc::Client* client=nullptr;
  void on_waiting_room(const std::vector<zc::WaitingRoomUser>& users) override {
    { std::lock_guard lock(mutex); waiting_count=users.size(); }
    if (!users.empty()) { client->admit_all(); client->admit_all(); }
  }
  void on_diagnostic(const std::string& text) override {
    std::lock_guard lock(mutex);
    if (text.starts_with("AdmitToMeeting")) ++attempts;
    if (text.starts_with("AdmitToMeeting SDKError=18")) ++limited;
  }
  void on_participants(const std::vector<zc::Participant>& users) override {
    std::lock_guard lock(mutex);
    for (auto& u:users) if (u.id>=5) admitted.insert(u.id);
    changed.notify_all();
  }
};
int main() {
  Queue queue;
  zc::detail::FakeAdmitLimit limit;
  std::vector<unsigned> ids{5,6,7,8,9};
  std::vector<std::pair<int,int>> attempts;
  const auto start=Queue::Clock::time_point{};
  for (int t=0;t<10;++t) {
    queue.reconcile(ids);
    for (auto id:ids) { queue.add(id); queue.add(id); }
    queue.tick(start+t*1s,[&](unsigned id) {
      const int result=limit.attempt(start+t*1s,2000);
      attempts.emplace_back(t,result);
      if (!result) std::erase(ids,id);
      return result;
    });
  }
  // Accepted at 0,3,6,9; every rate-limit rejection waits two seconds.
  assert((attempts==std::vector<std::pair<int,int>>{{0,0},{1,18},{3,0},{4,18},{6,0},{7,18},{9,0}}));
  queue.tick(start+10s,[&](unsigned) { return 18; });
  queue.tick(start+12s,[&](unsigned id) { std::erase(ids,id); return 0; });
  assert(ids.empty());
  queue.clear(); queue.add(1);
  int calls=0;
  for (int t=0;t<=10;++t) {
    queue.add(1); queue.tick(start+t*1s,[&](unsigned) { ++calls; return 0; });
  }
  assert(calls==2); // No duplicate until the 10-second in-flight timeout.
  queue.reconcile({}); queue.add(1);
  queue.tick(start+11s,[&](unsigned) { ++calls; return 0; });
  assert(calls==3);
  queue.clear(); queue.add(1);
  std::vector<int> times;
  for (int t=0;t<24;++t) queue.tick(start+t*1s,[&](unsigned) { times.push_back(t); return 18; });
  assert((times==std::vector<int>{0,2,6,14,22}));

  Probe probe;
  auto client=zc::make_fake_client({.scenario={},.waiting_guests=5});
  probe.client=client.get();
  client->set_events(&probe); client->set_auto_admit(true);
  zc::JoinParams params; params.display_name="Queue test"; client->join(params);
  Probe throttled;
  auto slow=zc::make_fake_client({.scenario={},.waiting_guests=2,.admit_interval_ms=2000});
  throttled.client=slow.get(); slow->set_events(&throttled); slow->set_auto_admit(true); slow->join(params);
  std::unique_lock lock(probe.mutex);
  assert(probe.changed.wait_for(lock,15s,[&] { return probe.admitted.size()==5; }));
  assert(probe.attempts==5 && probe.waiting_count==0);
  lock.unlock(); client->set_events(nullptr);
  std::unique_lock slow_lock(throttled.mutex);
  assert(throttled.changed.wait_for(slow_lock,5s,[&] { return throttled.admitted.size()==2; }));
  assert(throttled.attempts==3 && throttled.limited==1 && throttled.waiting_count==0);
  slow_lock.unlock(); slow->set_events(nullptr);
}
