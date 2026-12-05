#pragma once
#include "zc/client.h"
#include <atomic>
#include <functional>

namespace zc::detail {
inline const char* share_state_name(ShareState state) {
  switch (state) {
    case ShareState::Idle: return "Idle";
    case ShareState::PickerOpen: return "PickerOpen";
    case ShareState::Capturing: return "Capturing";
    case ShareState::Sending: return "Sending";
  }
  return "Idle";
}
// Commands run on the client worker; snapshots may be read on any thread.
// Cleanup must finish before idle(): a new picker cannot race the old session.
class ShareLifecycle {
 public:
  using Notify = std::function<void(ShareState, const std::string&, const std::string&)>;
  explicit ShareLifecycle(Notify notify) : notify_(std::move(notify)) {}
  ShareState state() const { return state_.load(); }
  bool begin(bool picker = true) {
    if (state() != ShareState::Idle) return false;
    change(picker ? ShareState::PickerOpen : ShareState::Capturing,
           picker ? "Choosing a screen…" : "Starting share…");
    return true;
  }
  void captured() { if (state() == ShareState::PickerOpen) change(ShareState::Capturing, "Starting share…"); }
  void sending() { if (state() == ShareState::Capturing) change(ShareState::Sending, ""); }
  // Used for every terminal cause, including an SDK StopShare failure.
  // Closing/joining the old capture precedes Idle and therefore the next begin.
  template<class Close, class Stop> bool finish(Close close, Stop stop, const std::string& note) {
    close();
    const bool stopped = stop();
    idle(stopped ? note : "Screen share stopped locally (SDK stop failed)");
    return stopped;
  }
  void idle(const std::string& note) { if (state() != ShareState::Idle) change(ShareState::Idle, note); }
 private:
  void change(ShareState next, const std::string& note) {
    const auto previous = state_.exchange(next);
    notify_(next, note, std::string("share state ") + share_state_name(previous) + " -> " + share_state_name(next) +
            (note.empty() ? "" : ": " + note));
  }
  std::atomic<ShareState> state_{ShareState::Idle};
  Notify notify_;
};
}
