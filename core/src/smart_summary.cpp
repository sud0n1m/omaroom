#include "smart_summary.h"

namespace zc::detail {

const char* smart_summary_state_name(SmartSummaryState s) {
  switch (s) {
    case SmartSummaryState::Unknown: return "Unknown";
    case SmartSummaryState::NotSupported: return "NotSupported";
    case SmartSummaryState::SupportedButDisabled: return "SupportedButDisabled";
    case SmartSummaryState::EnabledButNotStarted: return "EnabledButNotStarted";
    case SmartSummaryState::Started: return "Started";
    case SmartSummaryState::FailedToStart: return "FailedToStart";
  }
  return "Unknown";
}

SmartSummaryAction smart_summary_action(SmartSummaryState s, bool requested) {
  if (!requested) return SmartSummaryAction::None;
  if (s == SmartSummaryState::SupportedButDisabled) return SmartSummaryAction::Enable;
  if (s == SmartSummaryState::EnabledButNotStarted) return SmartSummaryAction::Start;
  return SmartSummaryAction::None;
}

bool smart_summary_auto_approve(bool requested, bool host) { return requested && host; }

std::string smart_summary_note(SmartSummaryState s) {
  switch (s) {
    case SmartSummaryState::Unknown: return "no smart summary state callback yet";
    case SmartSummaryState::NotSupported:
      return "not supported: AI Companion unavailable for this account or meeting; enable Meeting summary with AI Companion in Zoom web settings (account/group/user)";
    case SmartSummaryState::SupportedButDisabled: return "supported but disabled for this meeting";
    case SmartSummaryState::EnabledButNotStarted: return "enabled but not started";
    case SmartSummaryState::Started: return "meeting summary is running";
    case SmartSummaryState::FailedToStart: return "failed to start";
  }
  return {};
}

const char* smart_stop_call_name(SmartStopCall c) {
  switch (c) {
    case SmartStopCall::StopHandler: return "StopSmartSummary";
    case SmartStopCall::HelperStop: return "SmartSummaryHelper.StopSmartSummary";
    case SmartStopCall::TurnOffAll: return "TurnOffAllAICompanions";
  }
  return "StopSmartSummary";
}

std::vector<SmartStopCall> smart_summary_stop_plan(bool host_role, bool has_stop_handler,
                                                   bool has_helper, bool can_turn_off_all) {
  std::vector<SmartStopCall> plan;
  if (!host_role) return plan;
  if (has_stop_handler) plan.push_back(SmartStopCall::StopHandler);
  if (has_helper) plan.push_back(SmartStopCall::HelperStop);
  if (can_turn_off_all) plan.push_back(SmartStopCall::TurnOffAll);
  return plan;
}

std::string smart_summary_stop_refusal(bool host_role) {
  return host_role ? "no stop path: no stop handler, smart summary helper null, CanTurnOffAllAICompanions=false"
                   : "only the host can stop the summary";
}

std::string format_smart_summary(const SmartSummaryReport& r) {
  std::string out = std::string("smart_summary state=") + smart_summary_state_name(r.state) + " event=" + r.event;
  if (r.call.empty()) out += " call=none SDKError=none";
  else out += " call=" + r.call + " SDKError=" + std::to_string(r.sdk_error) + " (" + r.sdk_error_name + ")";
  if (!r.note.empty()) out += "; " + r.note;
  return out;
}

}  // namespace zc::detail
