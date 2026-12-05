// SDK-free timeout for a connect attempt (InitSDK through InMeeting or another
// settled state). ZoomClient records each SDK call and what it is waiting for;
// when the limit passes without settling, message() says where it stuck.
#pragma once
#include <chrono>
#include <string>

namespace zc::detail {
class ConnectWatchdog {
 public:
  using Clock = std::chrono::steady_clock;
  // A zero limit disables the watchdog.
  void start(Clock::time_point now, std::chrono::seconds limit);
  void stop() { active_ = false; }
  bool active() const { return active_; }
  // Any SDK progress restarts the clock; the limit is for a silent phase.
  void record(Clock::time_point now, const std::string& call, int sdk_error, const std::string& error_name);
  void waiting_for(Clock::time_point now, const std::string& what);
  bool expired(Clock::time_point now) const;
  // "Timed out after 30 s waiting for onAuthenticationReturn; last SDK call SDKAuth SDKError=0 (SDKERR_SUCCESS)"
  std::string message() const;
 private:
  bool active_ = false;
  std::chrono::seconds limit_{0};
  Clock::time_point deadline_{};
  std::string waiting_ = "InitSDK", last_call_;
  int last_error_ = 0; std::string last_error_name_;
};
}  // namespace zc::detail
