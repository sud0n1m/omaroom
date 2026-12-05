#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace zc::detail {
// Worker-owned recovery state, shared by the SDK adapter and constrained fake.
// A learned ceiling is lifted one class at a time after kRaiseAfter without
// failures, so a stream squeezed to 90p during a capacity crunch does not
// stay there for the rest of the meeting (2026-12-04).
struct RawSubscription {
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::seconds kRaiseAfter{30};
  unsigned failures=0, wrong_usage=0;
  uint32_t ceiling=1080;
  bool permission_wait=false;
  Clock::time_point next{}, lowered{};
  bool due(Clock::time_point now) const {
    return failures && !permission_wait && now>=next;
  }
  void success() { failures=wrong_usage=0; permission_wait=false; next={}; }
  int fail(bool wrong, bool permission, uint32_t attempted, Clock::time_point now) {
    permission_wait=permission;
    if (wrong && ++wrong_usage>=2) {
      ceiling=std::min(ceiling,attempted>720?720u:attempted>360?360u:attempted>180?180u:90u);
      lowered=now;
    }
    const int delay=failures==0?250:failures==1?1000:failures==2?3000:5000;
    ++failures; next=now+std::chrono::milliseconds(delay);
    return delay;
  }
  // True when the stream is healthy but held below what it is asked for.
  bool raise_due(uint32_t wanted, Clock::time_point now) const {
    return !failures && ceiling<1080 && ceiling<wanted && now-lowered>=kRaiseAfter;
  }
  void raise(Clock::time_point now) {
    ceiling=ceiling<180?180u:ceiling<360?360u:ceiling<720?720u:1080u;
    lowered=now;
  }
};
}
