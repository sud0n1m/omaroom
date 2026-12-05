#include "smart_summary.h"
#include <iostream>

using namespace zc::detail;
namespace {
int failures = 0;
void expect(bool ok, const std::string& what) { if (!ok) { std::cerr << "FAIL: " << what << '\n'; ++failures; } }
void expect_eq(const std::string& got, const std::string& want) {
  expect(got == want, "got \"" + got + "\" want \"" + want + "\"");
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

  if (failures) return 1;
  std::cout << "smart summary: state names, actions, approval policy and detail format passed\n";
}
