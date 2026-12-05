#pragma once
#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <vector>

namespace zc::detail {
// Worker-thread only. The caller reconciles SDK snapshots before pumping.
class AdmitQueue {
 public:
  using Clock = std::chrono::steady_clock;
  void clear() { *this = AdmitQueue{}; }
  void reconcile(const std::vector<unsigned>& ids) {
    auto absent = [&](unsigned id) { return std::find(ids.begin(), ids.end(), id)==ids.end(); };
    std::erase_if(queue_, absent);
    std::erase_if(inflight_, [&](const auto& row) { return absent(row.first); });
  }
  void add(unsigned id) {
    if (!inflight_.contains(id) && std::find(queue_.begin(),queue_.end(),id)==queue_.end()) queue_.push_back(id);
  }
  template<class Attempt> void tick(Clock::time_point now, Attempt attempt) {
    for (auto it=inflight_.begin(); it!=inflight_.end();) {
      if (now-it->second>=std::chrono::seconds(10)) { queue_.push_back(it->first); it=inflight_.erase(it); }
      else ++it;
    }
    if (queue_.empty() || now<next_) return;
    const auto id=queue_.front(); queue_.pop_front();
    // Mark before invoking external code; duplicate callbacks cannot enqueue it.
    inflight_[id]=now;
    const int result=attempt(id);
    if (result==18) {
      delay_=std::min(8,delay_*2);
      inflight_.erase(id); queue_.push_front(id);
    } else if (result==0) delay_=1;
    next_=now+std::chrono::seconds(delay_);
  }
 private:
  std::deque<unsigned> queue_;
  std::map<unsigned,Clock::time_point> inflight_;
  Clock::time_point next_{};
  int delay_=1;
};
// Fake SDK boundary: rejected attempts do not advance the accepted-call clock.
class FakeAdmitLimit {
 public:
  int attempt(AdmitQueue::Clock::time_point now, int interval_ms) {
    if (seen_ && now-last_<std::chrono::milliseconds(interval_ms)) return 18;
    seen_=true; last_=now; return 0;
  }
 private:
  bool seen_=false;
  AdmitQueue::Clock::time_point last_{};
};
}
