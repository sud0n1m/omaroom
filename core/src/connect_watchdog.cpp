#include "connect_watchdog.h"

namespace zc::detail {
void ConnectWatchdog::start(Clock::time_point now, std::chrono::seconds limit) {
  active_ = limit.count() > 0; limit_ = limit; deadline_ = now + limit;
  waiting_ = "InitSDK"; last_call_.clear(); last_error_ = 0; last_error_name_.clear();
}
void ConnectWatchdog::record(Clock::time_point now, const std::string& call, int sdk_error, const std::string& error_name) {
  if (!active_) return;
  last_call_ = call; last_error_ = sdk_error; last_error_name_ = error_name; deadline_ = now + limit_;
}
void ConnectWatchdog::waiting_for(Clock::time_point now, const std::string& what) {
  if (!active_) return;
  waiting_ = what; deadline_ = now + limit_;
}
bool ConnectWatchdog::expired(Clock::time_point now) const { return active_ && now >= deadline_; }
std::string ConnectWatchdog::message() const {
  std::string text = "Timed out after " + std::to_string(limit_.count()) + " s waiting for " + waiting_ + "; last SDK call ";
  if (last_call_.empty()) return text + "none";
  text += last_call_ + " SDKError=" + std::to_string(last_error_);
  if (!last_error_name_.empty()) text += " (" + last_error_name_ + ")";
  return text;
}
}  // namespace zc::detail
