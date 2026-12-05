// AI Companion smart summary state machine, SDK-free so the fake and the unit
// tests share ZoomClient's on_ai_companion detail strings.
// See docs/DECISIONS.md.
#pragma once
#include <cstdint>
#include <string>

namespace zc::detail {

// Mirrors IMeetingAICompanionSmartSummaryHelperEvent state callbacks.
enum class SmartSummaryState : uint8_t {
  Unknown, NotSupported, SupportedButDisabled, EnabledButNotStarted, Started, FailedToStart
};
enum class SmartSummaryAction : uint8_t { None, Enable, Start };

// "NotSupported", ... ("Unknown" before the first state callback).
const char* smart_summary_state_name(SmartSummaryState s);
// What to do on entering `s`: only acts when enable_ai_companion() was requested.
SmartSummaryAction smart_summary_action(SmartSummaryState s, bool requested);
// Participant enable/start requests are auto-approved only by a requesting host.
bool smart_summary_auto_approve(bool requested, bool host);
// User-facing meaning of a state, naming the Zoom setting involved.
std::string smart_summary_note(SmartSummaryState s);

// One on_ai_companion detail. `call` empty means no SDK call was made.
struct SmartSummaryReport {
  SmartSummaryState state = SmartSummaryState::Unknown;
  std::string event;           // SDK callback or client method that triggered this
  std::string call;            // SDK method invoked, or empty
  int sdk_error = 0;           // SDKError of `call`
  std::string sdk_error_name;  // e.g. SDKERR_SUCCESS
  std::string note;
};
// "smart_summary state=S event=E call=C SDKError=N (NAME); note", with
// "call=none SDKError=none" when no SDK call was made.
std::string format_smart_summary(const SmartSummaryReport& r);

}  // namespace zc::detail
