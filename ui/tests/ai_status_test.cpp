#include "aicompanionstatus.h"

#include <QTest>

using omaroom::aiCompanionStatusFromDetail;
using omaroom::parseSmartSummaryDetail;

namespace {

// Example structured smart_summary detail (see docs/DECISIONS.md).
const QString kDocEnable = QStringLiteral(
    "smart_summary state=SupportedButDisabled event=enable_ai_companion "
    "call=EnableSmartSummary SDKError=0 (SDKERR_SUCCESS); IsForRequest=false; "
    "enabling; awaiting EnabledButNotStarted");

}  // namespace

class AiStatusTest : public QObject {
  Q_OBJECT

 private slots:
  void parsesDocumentedExample() {
    const auto d = parseSmartSummaryDetail(kDocEnable);
    QVERIFY(d.valid);
    QCOMPARE(d.state, QStringLiteral("SupportedButDisabled"));
    QCOMPARE(d.event, QStringLiteral("enable_ai_companion"));
    QCOMPARE(d.call, QStringLiteral("EnableSmartSummary"));
    QVERIFY(d.hasSdkError);
    QCOMPARE(d.sdkError, 0);
    QCOMPARE(d.sdkErrorName, QStringLiteral("SDKERR_SUCCESS"));
    QCOMPARE(d.note, QStringLiteral(
        "IsForRequest=false; enabling; awaiting EnabledButNotStarted"));
  }

  void parsesNoCall() {
    const auto d = parseSmartSummaryDetail(QStringLiteral(
        "smart_summary state=Started event=onSmartSummaryStateStarted call=none SDKError=none"));
    QVERIFY(d.valid);
    QCOMPARE(d.state, QStringLiteral("Started"));
    QVERIFY(d.call.isEmpty());
    QVERIFY(!d.hasSdkError);
    QVERIFY(d.note.isEmpty());
  }

  void mapsStates_data() {
    QTest::addColumn<bool>("on");
    QTest::addColumn<QString>("detail");
    QTest::addColumn<QString>("previous");
    QTest::addColumn<QString>("status");
    QTest::addColumn<QString>("label");
    QTest::addColumn<bool>("hasHint");

    QTest::newRow("doc example: pending EnableSmartSummary")
        << false << kDocEnable << "Off" << "Requested" << "Summary requested" << false;
    // IsForRequest=false in the note must not read as Requested.
    QTest::newRow("SupportedButDisabled, no action")
        << false
        << "smart_summary state=SupportedButDisabled event=onSmartSummaryStateSupportedButDisabled "
           "call=none SDKError=none; supported but disabled for this meeting; IsForRequest=false; "
           "no action: enable_ai_companion not requested"
        << "Off" << "Off" << "Summary off" << false;
    QTest::newRow("EnabledButNotStarted entry after a request stays Requested")
        << false
        << "smart_summary state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted "
           "call=none SDKError=none; enabled but not started; IsForRequest=false"
        << "Requested" << "Requested" << "Summary requested" << false;
    QTest::newRow("EnabledButNotStarted, nothing requested")
        << false
        << "smart_summary state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted "
           "call=none SDKError=none; enabled but not started; IsForRequest=false; "
           "no action: enable_ai_companion not requested"
        << "Off" << "Off" << "Summary not started" << false;
    QTest::newRow("pending StartSmartSummary")
        << false
        << "smart_summary state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted "
           "call=StartSmartSummary SDKError=0 (SDKERR_SUCCESS); IsForRequest=false; starting; "
           "awaiting Started"
        << "Requested" << "Requested" << "Summary requested" << false;
    QTest::newRow("Started")
        << true
        << "smart_summary state=Started event=onSmartSummaryStateStarted call=none SDKError=none; "
           "meeting summary is running"
        << "Requested" << "On" << "Summary running" << false;
    QTest::newRow("NotSupported")
        << false
        << "smart_summary state=NotSupported event=onSmartSummaryStateNotSupported call=none "
           "SDKError=none; not supported: AI Companion unavailable for this account or meeting; "
           "enable Meeting summary with AI Companion in Zoom web settings (account/group/user)"
        << "Off" << "Unavailable" << "AI unavailable" << true;
    QTest::newRow("StartSmartSummary SDKERR_NO_PERMISSION")
        << false
        << "smart_summary state=EnabledButNotStarted event=enable_ai_companion "
           "call=StartSmartSummary SDKError=12 (SDKERR_NO_PERMISSION); failed"
        << "Requested" << "Off" << "Summary failed" << true;
    QTest::newRow("FailedToStart bTimeout=true")
        << false
        << "smart_summary state=FailedToStart event=onFailedToStartSmartSummary call=none "
           "SDKError=none; bTimeout=true; timed out (host did not respond?)"
        << "Requested" << "Off" << "Summary failed" << true;
    QTest::newRow("meeting ended resets")
        << false
        << "smart_summary state=Unknown event=onMeetingStatusChanged call=none SDKError=none; "
           "meeting ended"
        << "On" << "Off" << "AI off" << false;
    // disable_ai_companion(): stop is pending until the SDK leaves Started.
    QTest::newRow("stop called")
        << true
        << "smart_summary state=Started event=disable_ai_companion call=StopSmartSummary SDKError=0 (SDKERR_SUCCESS); "
           "stopping; awaiting the next smart summary state"
        << "On" << "On" << "Summary stopping" << false;
    QTest::newRow("stopped")
        << false
        << "smart_summary state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted "
           "call=none SDKError=none; enabled but not started; IsForRequest=false; "
           "no action: enable_ai_companion not requested"
        << "On" << "Off" << "Summary stopped" << false;
    QTest::newRow("stop refused: not host")
        << true
        << "smart_summary state=Started event=disable_ai_companion call=none SDKError=none; "
           "only the host can stop the summary"
        << "On" << "On" << "Summary running" << true;
    QTest::newRow("stop failed")
        << true
        << "smart_summary state=Started event=disable_ai_companion call=TurnOffAllAICompanions SDKError=12 (SDKERR_NO_PERMISSION); "
           "stop failed"
        << "On" << "On" << "Summary running" << true;
    QTest::newRow("legacy keywords: awaiting")
        << false << "TurnOnAllAICompanions SDKError=0; awaiting activation"
        << "Off" << "Requested" << "AI requested" << false;
    QTest::newRow("legacy keywords: CanTurnOnAllAICompanions=false")
        << false << "CanTurnOnAllAICompanions=false"
        << "Off" << "Unavailable" << "AI unavailable" << true;
    QTest::newRow("legacy keywords: on")
        << true << "active=true" << "Off" << "On" << "AI on" << false;
  }

  void mapsStates() {
    QFETCH(bool, on);
    QFETCH(QString, detail);
    QFETCH(QString, previous);
    QFETCH(QString, status);
    QFETCH(QString, label);
    QFETCH(bool, hasHint);
    const auto s = aiCompanionStatusFromDetail(on, detail, previous);
    QCOMPARE(s.status, status);
    QCOMPARE(s.label, label);
    QCOMPARE(!s.hint.isEmpty(), hasHint);
  }

  void failureHintCarriesNote() {
    const auto s = aiCompanionStatusFromDetail(false, QStringLiteral(
        "smart_summary state=FailedToStart event=onFailedToStartSmartSummary call=none "
        "SDKError=none; bTimeout=true; timed out (host did not respond?)"), QStringLiteral("Requested"));
    QCOMPARE(s.hint, QStringLiteral("bTimeout=true; timed out (host did not respond?)"));
    const auto e = aiCompanionStatusFromDetail(false, QStringLiteral(
        "smart_summary state=EnabledButNotStarted event=enable_ai_companion "
        "call=StartSmartSummary SDKError=12 (SDKERR_NO_PERMISSION); failed"), QStringLiteral("Requested"));
    QCOMPARE(e.hint, QStringLiteral("StartSmartSummary returned SDKERR_NO_PERMISSION; failed"));
    const auto u = aiCompanionStatusFromDetail(false, QStringLiteral(
        "smart_summary state=NotSupported event=onSmartSummaryStateNotSupported call=none SDKError=none"),
        QStringLiteral("Off"));
    QVERIFY(u.hint.contains(QStringLiteral("AI Companion")));
  }

  // The fake client's enable_ai_companion() sequence (core/src/fake_client.cpp)
  // must read Off, then Requested throughout, then On.
  void stopRefusalHintIsTheNote() {
    const auto s = aiCompanionStatusFromDetail(true, QStringLiteral(
        "smart_summary state=Started event=disable_ai_companion call=none SDKError=none; "
        "only the host can stop the summary"), QStringLiteral("On"));
    QCOMPARE(s.hint, QStringLiteral("only the host can stop the summary"));
  }

  void fakeSequence() {
    const struct { bool on; const char* detail; const char* status; } steps[] = {
        {false, "smart_summary state=SupportedButDisabled event=onSmartSummaryStateSupportedButDisabled "
                "call=none SDKError=none; supported but disabled for this meeting; IsForRequest=false; "
                "no action: enable_ai_companion not requested (fake)", "Off"},
        {false, "smart_summary state=SupportedButDisabled event=enable_ai_companion "
                "call=EnableSmartSummary SDKError=0 (SDKERR_SUCCESS); IsForRequest=false; enabling; "
                "awaiting EnabledButNotStarted (fake)", "Requested"},
        {false, "smart_summary state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted "
                "call=none SDKError=none; enabled but not started; IsForRequest=false (fake)", "Requested"},
        {false, "smart_summary state=EnabledButNotStarted event=onSmartSummaryStateEnabledButNotStarted "
                "call=StartSmartSummary SDKError=0 (SDKERR_SUCCESS); IsForRequest=false; starting; "
                "awaiting Started (fake)", "Requested"},
        {true, "smart_summary state=Started event=onSmartSummaryStateStarted call=none SDKError=none; "
               "meeting summary is running (fake)", "On"},
    };
    QString previous = QStringLiteral("Off");
    for (const auto& step : steps) {
      const auto s = aiCompanionStatusFromDetail(step.on, QString::fromLatin1(step.detail), previous);
      QCOMPARE(s.status, QString::fromLatin1(step.status));
      previous = s.status;
    }
  }
};

QTEST_GUILESS_MAIN(AiStatusTest)
#include "ai_status_test.moc"
