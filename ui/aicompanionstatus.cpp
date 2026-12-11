#include "aicompanionstatus.h"

#include <QStringList>

namespace omaroom {
namespace {

const QString kPrefix = QStringLiteral("smart_summary ");

AiCompanionStatus make(const char* status, const char* label,
                       const QString& hint = {}) {
  return {QString::fromLatin1(status), QString::fromLatin1(label), hint};
}

AiCompanionStatus fromSmartSummary(bool on, const SmartSummaryDetail& d,
                                   const QString& previousStatus) {
  const bool running = on || d.state == QLatin1String("Started");
  // disable_ai_companion: the summary keeps running until the SDK leaves Started.
  const bool stopping = d.event == QLatin1String("disable_ai_companion");
  if (stopping && !d.call.isEmpty()) {
    if (d.hasSdkError && d.sdkError != 0) {
      QString hint = d.call + QStringLiteral(" returned ") + d.sdkErrorName;
      if (!d.note.isEmpty()) hint += QStringLiteral("; ") + d.note;
      return running ? make("On", "Summary running", hint) : make("Off", "Summary failed", hint);
    }
    return make("On", "Summary stopping");
  }
  if (running)  // a refused stop says why (e.g. only the host can stop it)
    return make("On", "Summary running", stopping ? d.note : QString());
  if (d.state == QLatin1String("NotSupported"))
    return make("Unavailable", "AI unavailable",
                QStringLiteral("Enable \"Meeting summary with AI Companion\" in "
                               "Zoom web settings (Settings → AI Companion)."));
  if (d.state == QLatin1String("FailedToStart"))
    return make("Off", "Summary failed", d.note);
  if (!d.call.isEmpty()) {
    if (d.hasSdkError && d.sdkError != 0) {
      QString hint = d.call + QStringLiteral(" returned ") + d.sdkErrorName;
      if (!d.note.isEmpty()) hint += QStringLiteral("; ") + d.note;
      return make("Off", "Summary failed", hint);
    }
    return make("Requested", "Summary requested");
  }
  const bool pendingState = d.state == QLatin1String("SupportedButDisabled") ||
                            d.state == QLatin1String("EnabledButNotStarted");
  if (pendingState && previousStatus == QLatin1String("Requested"))
    return make("Requested", "Summary requested");
  if (d.state == QLatin1String("SupportedButDisabled"))
    return make("Off", "Summary off");
  if (d.state == QLatin1String("EnabledButNotStarted"))
    return make("Off", previousStatus == QLatin1String("On") ? "Summary stopped" : "Summary not started");
  return make("Off", "AI off");
}

// Details that predate the smart_summary format.
AiCompanionStatus fromKeywords(bool on, const QString& detail) {
  if (on) return make("On", "AI on");
  const QString normalized = detail.toLower();
  for (const char* word :
       {"unavailable", "unsupported", "not available", "denied", "declined",
        "timed out", "failed", "canturnonallaicompanions=false",
        "canrequestturnonallaicompanions=false"}) {
    if (normalized.contains(QLatin1String(word)))
      return make("Unavailable", "AI unavailable", detail);
  }
  for (const char* word : {"request", "pending", "waiting", "awaiting"}) {
    if (normalized.contains(QLatin1String(word)))
      return make("Requested", "AI requested");
  }
  return make("Off", "AI off");
}

}  // namespace

SmartSummaryDetail parseSmartSummaryDetail(const QString& detail) {
  SmartSummaryDetail d;
  if (!detail.startsWith(kPrefix)) return d;
  d.valid = true;
  const qsizetype split = detail.indexOf(QStringLiteral("; "));
  const QString header = split < 0 ? detail : detail.left(split);
  if (split >= 0) d.note = detail.mid(split + 2);
  const QStringList tokens = header.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  for (const QString& token : tokens) {
    if (token.startsWith(QLatin1Char('(')) && token.endsWith(QLatin1Char(')'))) {
      d.sdkErrorName = token.mid(1, token.size() - 2);
      continue;
    }
    const qsizetype eq = token.indexOf(QLatin1Char('='));
    if (eq <= 0) continue;
    const QString key = token.left(eq);
    const QString value = token.mid(eq + 1);
    if (key == QLatin1String("state")) {
      d.state = value;
    } else if (key == QLatin1String("event")) {
      d.event = value;
    } else if (key == QLatin1String("call")) {
      d.call = value == QLatin1String("none") ? QString() : value;
    } else if (key == QLatin1String("SDKError") && value != QLatin1String("none")) {
      d.sdkError = value.toInt(&d.hasSdkError);
    }
  }
  return d;
}

AiCompanionStatus aiCompanionStatusFromDetail(bool on, const QString& detail,
                                              const QString& previousStatus) {
  const SmartSummaryDetail parsed = parseSmartSummaryDetail(detail);
  if (parsed.valid) return fromSmartSummary(on, parsed, previousStatus);
  return fromKeywords(on, detail);
}

}  // namespace omaroom
