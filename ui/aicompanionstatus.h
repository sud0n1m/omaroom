// Maps an on_ai_companion detail string to what the UI shows. Details from
// core have the form "smart_summary state=S event=E call=C SDKError=N (NAME);
// note" (docs/DECISIONS.md); anything else is
// read with the older keyword heuristics.
#pragma once

#include <QString>

namespace omaroom {

struct AiCompanionStatus {
  QString status;  // "On", "Off", "Requested" or "Unavailable"
  QString label;   // short human label for the bottom bar and toast
  QString hint;    // why, when the user can act on it; empty otherwise
};

// Fields of a smart_summary detail. `valid` is false for other strings.
struct SmartSummaryDetail {
  bool valid = false;
  QString state;
  QString event;
  QString call;          // empty for call=none
  bool hasSdkError = false;
  int sdkError = 0;
  QString sdkErrorName;  // e.g. SDKERR_SUCCESS
  QString note;          // everything after the first "; "
};

SmartSummaryDetail parseSmartSummaryDetail(const QString& detail);

// `previousStatus` keeps Requested across the call=none report that core emits
// when entering SupportedButDisabled/EnabledButNotStarted, before it makes the
// next call.
AiCompanionStatus aiCompanionStatusFromDetail(bool on, const QString& detail,
                                              const QString& previousStatus);

}  // namespace omaroom
