#include "smart_summary.h"
#include "zc/client.h"
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <vector>

using namespace zc::detail;
namespace {
int failures = 0;
void expect(bool ok, const std::string& what) { if (!ok) { std::cerr << "FAIL: " << what << '\n'; ++failures; } }
void expect_eq(const std::string& got, const std::string& want) {
  expect(got == want, "got \"" + got + "\" want \"" + want + "\"");
}

struct AiProbe : zc::ClientEvents {
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<std::pair<bool, std::string>> details;
  void on_state(zc::MeetingState, const std::string&) override { std::lock_guard lock(mutex); changed.notify_all(); }
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_error(const std::string&) override {}
  void on_ai_companion(bool on, const std::string& d) override {
    std::lock_guard lock(mutex); details.emplace_back(on, d); changed.notify_all();
  }
  bool wait_for(const std::string& needle, bool* on = nullptr) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, std::chrono::seconds(3), [&] {
      for (const auto& [o, d] : details) if (d.find(needle) != std::string::npos) { if (on) *on = o; return true; }
      return false;
    });
  }
  size_t count() { std::lock_guard lock(mutex); return details.size(); }
  std::pair<bool, std::string> last() { std::lock_guard lock(mutex); return details.back(); }
};

// Joins the fake (as host, or "nonhost"), starts the summary, then stops it.
void fake_stop(const std::string& scenario) {
  AiProbe probe;
  auto client = zc::make_fake_client({scenario});
  client->set_events(&probe);
  client->join({"123", "", "Test", ""});
  {
    std::unique_lock lock(probe.mutex);
    probe.changed.wait_for(lock, std::chrono::seconds(3), [&] { return client->state() == zc::MeetingState::InMeeting; });
  }
  expect(client->state() == zc::MeetingState::InMeeting, scenario + ": in meeting");
  client->enable_ai_companion();
  bool on = false;
  expect(probe.wait_for("event=onSmartSummaryStateStarted", &on) && on, scenario + ": summary running");
  const auto before = probe.count();
  client->disable_ai_companion();
  if (scenario == "nonhost") {
    expect(probe.wait_for("only the host can stop the summary", &on), "participant gets a clear message");
    expect(on, "participant: summary still running");
    const auto d = probe.last().second;
    expect(d.find("event=disable_ai_companion call=none SDKError=none") != std::string::npos, "participant: no SDK call: " + d);
  } else {
    expect(probe.wait_for("event=disable_ai_companion call=StopSmartSummary SDKError=0", &on), "host: StopSmartSummary called");
    expect(probe.wait_for("event=onSmartSummaryStateEnabledButNotStarted call=none SDKError=none; enabled but not started; IsForRequest=false; no action"),
           "host: stop leaves Started without restarting");
    expect(probe.count() > before && !probe.last().first, "host: summary is off after stop");
    client->enable_ai_companion();  // can start again
    std::unique_lock lock(probe.mutex);
    expect(probe.changed.wait_for(lock, std::chrono::seconds(3), [&] { return probe.details.back().first; }), "host: restart after stop");
  }
  client->leave();
  client->set_events(nullptr);
}
}
int main() {
  using S = SmartSummaryState; using A = SmartSummaryAction;
  expect_eq(smart_summary_state_name(S::Unknown), "Unknown");
  expect_eq(smart_summary_state_name(S::NotSupported), "NotSupported");
  expect_eq(smart_summary_state_name(S::SupportedButDisabled), "SupportedButDisabled");
  expect_eq(smart_summary_state_name(S::EnabledButNotStarted), "EnabledButNotStarted");
  expect_eq(smart_summary_state_name(S::Started), "Started");
  expect_eq(smart_summary_state_name(S::FailedToStart), "FailedToStart");

  for (auto s : {S::Unknown, S::NotSupported, S::SupportedButDisabled, S::EnabledButNotStarted, S::Started, S::FailedToStart})
    expect(smart_summary_action(s, false) == A::None, std::string("no action unrequested in ") + smart_summary_state_name(s));
  expect(smart_summary_action(S::SupportedButDisabled, true) == A::Enable, "requested SupportedButDisabled enables");
  expect(smart_summary_action(S::EnabledButNotStarted, true) == A::Start, "requested EnabledButNotStarted starts");
  for (auto s : {S::Unknown, S::NotSupported, S::Started, S::FailedToStart})
    expect(smart_summary_action(s, true) == A::None, std::string("no action requested in ") + smart_summary_state_name(s));

  expect(smart_summary_auto_approve(true, true), "requesting host approves");
  expect(!smart_summary_auto_approve(false, true), "host without request only reports");
  expect(!smart_summary_auto_approve(true, false), "participant never approves");
  expect(smart_summary_note(S::NotSupported).find("Zoom web settings") != std::string::npos, "NotSupported names the settings fix");

  expect_eq(format_smart_summary({S::SupportedButDisabled, "onSmartSummaryStateSupportedButDisabled", "EnableSmartSummary", 0, "SDKERR_SUCCESS", "IsForRequest=false"}),
    "smart_summary state=SupportedButDisabled event=onSmartSummaryStateSupportedButDisabled call=EnableSmartSummary SDKError=0 (SDKERR_SUCCESS); IsForRequest=false");
  expect_eq(format_smart_summary({S::Started, "onSmartSummaryStateStarted", "", 0, "", ""}),
    "smart_summary state=Started event=onSmartSummaryStateStarted call=none SDKError=none");
  expect_eq(format_smart_summary({S::EnabledButNotStarted, "enable_ai_companion", "StartSmartSummary", 12, "SDKERR_NO_PERMISSION", "failed"}),
    "smart_summary state=EnabledButNotStarted event=enable_ai_companion call=StartSmartSummary SDKError=12 (SDKERR_NO_PERMISSION); failed");

  using C = SmartStopCall;
  expect(smart_summary_stop_plan(false, true, true, true).empty(), "participants never call a stop");
  expect(smart_summary_stop_plan(true, true, true, true) == std::vector<C>{C::StopHandler, C::HelperStop, C::TurnOffAll},
         "host stop order: handler, helper, TurnOffAllAICompanions");
  expect(smart_summary_stop_plan(true, false, true, false) == std::vector<C>{C::HelperStop}, "host without handler uses the helper");
  expect(smart_summary_stop_plan(true, false, false, true) == std::vector<C>{C::TurnOffAll}, "host without helper turns off all");
  expect(smart_summary_stop_plan(true, false, false, false).empty(), "no stop path");
  expect_eq(smart_summary_stop_refusal(false), "only the host can stop the summary");
  expect(smart_summary_stop_refusal(true).find("CanTurnOffAllAICompanions=false") != std::string::npos, "host refusal names the gate");
  expect_eq(smart_stop_call_name(C::StopHandler), "StopSmartSummary");
  expect_eq(smart_stop_call_name(C::TurnOffAll), "TurnOffAllAICompanions");
  fake_stop("");
  fake_stop("nonhost");

  if (failures) return 1;
  std::cout << "smart summary: state names, actions, approval policy, stop policy and detail format passed\n";
}
