#include "zc/video_resolution.h"
#include "graphicsbackend.h"
#include "appcontroller.h"
#include <QSettings>
#include <QSignalSpy>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
#include <QElapsedTimer>
#include <limits>
#include <QTimer>
#include <QThread>
#include <atomic>
#include "meetingcache.h"
#include "linklaunch.h"
#include "activitypolicy.h"
#include "windowactivity.h"
#include "guistallwatch.h"
#include <QAbstractItemModelTester>

class ControllerTest : public QObject {
  Q_OBJECT
 private:
  QTemporaryDir config_;
 private slots:
  void participantModelIdentity() {
    ParticipantModel model;
    QAbstractItemModelTester tester(&model,QAbstractItemModelTester::FailureReportingMode::QtTest);
    auto person=[](uint id, bool talking=false) { return QVariantMap{{"id",id},{"talking",talking}}; };
    model.update({person(1),person(2)});
    QPersistentModelIndex second=model.index(1);
    QSignalSpy resets(&model,&QAbstractItemModel::modelReset);
    QSignalSpy changes(&model,&QAbstractItemModel::dataChanged);
    model.update({person(1),person(2,true)});
    QCOMPARE(changes.count(),1); QVERIFY(second.isValid());
    model.update({person(2,true),person(3),person(1)});
    QCOMPARE(second.row(),0);
    model.update({person(2)});
    QCOMPARE(second.row(),0); QCOMPARE(resets.count(),0);
    model.update({}); QVERIFY(!second.isValid());
  }
  void guiWatchdogSamplesWhileGuiBlocked() {
    std::atomic<const char*> activity{"test-futex"};
    std::mutex outputMutex;
    QStringList output;
    GuiStallWatch watch(activity,[&](const QString& line) { std::lock_guard lock(outputMutex); output.append(line); });
    watch.event=77; watch.enabled=true;
    std::mutex blocked;
    std::atomic<bool> ready{false};
    std::thread holder([&] {
      std::lock_guard lock(blocked); ready=true;
      std::this_thread::sleep_for(std::chrono::milliseconds(350));
    });
    while (!ready.load()) std::this_thread::yield();
    { std::lock_guard lock(blocked); } // GUI heartbeat cannot advance here.
    holder.join();
    watch.heartbeat=GuiStallWatch::now(); watch.enabled=false;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    {
      std::lock_guard lock(outputMutex);
      QCOMPARE(output.size(),1);
      QVERIFY(output.front().contains("last_window_event=77"));
      QVERIFY(output.front().contains("last_gui_activity=test-futex"));
      // Kernel symbols may be futex_wait_queue or __futex_wait.
      QVERIFY(output.front().contains(QRegularExpression("dominant_wchan=\\S*futex")));
      QVERIFY(!output.front().contains("futex=0"));
    }
    activity="test-running";
    watch.heartbeat=GuiStallWatch::now(); watch.enabled=true;
    const auto until=GuiStallWatch::now()+350000000;
    while (GuiStallWatch::now()<until) std::atomic_signal_fence(std::memory_order_seq_cst);
    watch.heartbeat=GuiStallWatch::now(); watch.enabled=false;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    std::lock_guard lock(outputMutex);
    QCOMPARE(output.size(),2);
    QVERIFY(output.back().contains("last_gui_activity=test-running"));
    QVERIFY(!output.back().contains("running=0"));
  }
  void initTestCase() {
    QVERIFY(config_.isValid());
    qputenv("XDG_CONFIG_HOME", config_.path().toUtf8());
    qputenv("XDG_STATE_HOME", config_.path().toUtf8());
  }
  void init() {
    QSettings(config_.path() + "/omaroom/settings.ini", QSettings::IniFormat).clear();
  }
  void graphicsSettingPersists() {
    AppController controller(true);
    QCOMPARE(controller.graphicsBackend(), QString("vulkan"));
    QVERIFY(!controller.graphicsRestartRequired());
    controller.setGraphicsBackend("opengl");
    QVERIFY(controller.graphicsRestartRequired());
    QCOMPARE(QSettings(omaroom::settingsPath(), QSettings::IniFormat).value("media/graphicsBackend").toString(), QString("opengl"));
    AppController restarted(true);
    QCOMPARE(restarted.graphicsBackend(), QString("opengl"));
    QVERIFY(!restarted.graphicsRestartRequired());
    restarted.setGraphicsBackend("invalid");
    QCOMPARE(restarted.graphicsBackend(), QString("opengl"));
    restarted.setGraphicsBackend("auto");
    QCOMPARE(QSettings(omaroom::settingsPath(), QSettings::IniFormat).value("media/graphicsBackend").toString(), QString("auto"));
  }
  void graphicsSelectionAndLog() {
    const auto original = qgetenv("QSG_RHI_BACKEND");
    qunsetenv("QSG_RHI_BACKEND");
    QCOMPARE(omaroom::selectGraphicsBackend().backend, QString("vulkan"));
    QCOMPARE(omaroom::selectGraphicsBackend().source, QString("default"));
    QSettings(omaroom::settingsPath(), QSettings::IniFormat).setValue("media/graphicsBackend", "opengl");
    QCOMPARE(omaroom::selectGraphicsBackend().backend, QString("opengl"));
    QCOMPARE(omaroom::selectGraphicsBackend().source, QString("setting"));
    for (const auto& value : {"auto", "invalid"}) {
      QSettings(omaroom::settingsPath(), QSettings::IniFormat).setValue("media/graphicsBackend", value);
      QCOMPARE(omaroom::selectGraphicsBackend().backend, QString("vulkan"));
    }
    QSettings(omaroom::settingsPath(), QSettings::IniFormat).setValue("media/graphicsBackend", "opengl");
    qputenv("QSG_RHI_BACKEND", "vulkan");
    QCOMPARE(omaroom::selectGraphicsBackend().backend, QString("vulkan"));
    QCOMPARE(omaroom::selectGraphicsBackend().source, QString("env"));
    if (original.isNull()) qunsetenv("QSG_RHI_BACKEND"); else qputenv("QSG_RHI_BACKEND", original);
    QCOMPARE(omaroom::renderLogLine("opengl", "setting", "Intel GPU"), QString("backend=opengl source=setting loop=basic gpu=Intel GPU"));
    QCOMPARE(omaroom::fallbackGraphicsBackend("vulkan", false, false), QString("opengl"));
    QCOMPARE(omaroom::fallbackGraphicsBackend("opengl", false, false), QString("vulkan"));
    QVERIFY(omaroom::fallbackGraphicsBackend("vulkan", true, false).isEmpty());
    QVERIFY(omaroom::fallbackGraphicsBackend("opengl", false, true).isEmpty());
  }
  void linkLaunchRouting_data() {
    QTest::addColumn<bool>("signedIn"); QTest::addColumn<bool>("enabled");
    QTest::addColumn<bool>("owned"); QTest::addColumn<QString>("status");
    QTest::addColumn<QString>("route");
    QTest::newRow("signed-out") << false << true << false << QStringLiteral("waiting") << QStringLiteral("");
    QTest::newRow("disabled") << true << false << true << QStringLiteral("waiting") << QStringLiteral("");
    QTest::newRow("guest") << true << true << false << QStringLiteral("started") << QStringLiteral("join");
    QTest::newRow("host") << true << true << true << QStringLiteral("waiting") << QStringLiteral("start-as-host");
    QTest::newRow("owner-in-running-room") << true << true << true << QStringLiteral("started") << QStringLiteral("join-as-owner");
  }
  void linkLaunchRouting() {
    QFETCH(bool, signedIn); QFETCH(bool, enabled); QFETCH(bool, owned);
    QFETCH(QString, status); QFETCH(QString, route);
    QCOMPARE(omaroom::joinLinkImmediately(enabled, true, signedIn), !route.isEmpty());
    QVERIFY(!omaroom::joinLinkImmediately(enabled, false, signedIn));
    const auto path = config_.path() + "/link-token.json";
    QFile::remove(path);
    if (signedIn) {
      QFile token(path); QVERIFY(token.open(QIODevice::WriteOnly));
      token.write(R"({"client_id":"id","access_token":"access","refresh_token":"refresh","expires_at":4000000000})");
      token.close(); QVERIFY(token.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
    }
    std::atomic<int> lists{0}, zaks{0}, lookups{0};
    zc::OAuthOptions options; options.token_path = path.toStdString();
    auto oauth = std::make_shared<zc::OAuthClient>(zc::SdkCredentials{"id", "secret"}, options,
      [&](const zc::OAuthHttpRequest& request) -> zc::OAuthHttpResponse {
        if (request.url.find("/meetings?") != std::string::npos) { ++lists; return {200, R"({"meetings":[]})"}; }
        if (request.url.ends_with("/zak")) { ++zaks; return {200, R"({"token":"fresh-link-zak"})"}; }
        if (request.url.ends_with("/jointoken/local_recording"))
          return {400, R"({"code":4711,"message":"Invalid access token, does not contain scopes:[meeting:read:local_recording_token]."})"};
        if (request.url.find("/meetings/") != std::string::npos) {
          ++lookups;
          return {200, "{\"host_id\":\"" + std::string(owned ? "me" : "other") + "\",\"status\":\"" + status.toStdString() + "\",\"password\":\"API-passcode\"}"};
        }
        return {200, R"({"id":"me","display_name":"Link User"})"};
      });
    AppController controller(true, nullptr, oauth, true);
    controller.setJoinLinksImmediately(enabled);
    QCOMPARE(QSettings(config_.path() + "/omaroom/settings.ini", QSettings::IniFormat)
             .value("join/linksImmediately", true).toBool(), enabled);
    controller.launchLink("zoommtg://zoom.us/join?confno=123456789&pwd=Link-passcode");
    if (signedIn) QTRY_COMPARE(controller.authState(), QString("Signed in"));
    QTRY_VERIFY(!controller.linkConnecting());
    QCOMPARE(controller.inMeeting(), !route.isEmpty());
    QCOMPARE(lists.load(), 0); // No list fetch/cache path on any URL launch.
    QCOMPARE(zaks.load(), !route.isEmpty() ? 1 : 0);
    QCOMPARE(lookups.load(), !route.isEmpty() ? 1 : 0);
    if (!route.isEmpty()) {
      QCOMPARE(controller.meetingPasscode(), QString("Link-passcode"));
      QFile log(config_.path() + "/omaroom/logs/latest"); QVERIFY(log.open(QIODevice::ReadOnly));
      const auto text = log.readAll();
      QVERIFY(text.contains(("route " + route).toUtf8()));
      QVERIFY(text.contains("phase=ownership known"));
      QCOMPARE(text.count("phase=fresh ZAK fetched"), 1);
      controller.leave();
    }
  }
  void guestJoinIdentity_data() {
    QTest::addColumn<bool>("signedIn");
    QTest::addColumn<int>("zakResult");
    QTest::newRow("authenticated") << true << 200;
    QTest::newRow("zak-http-failure") << true << 403;
    QTest::newRow("zak-empty") << true << 204;
    QTest::newRow("signed-out") << false << 200;
  }
  void guestJoinIdentity() {
    QFETCH(bool, signedIn); QFETCH(int, zakResult);
    const auto path = config_.path() + "/guest-token.json";
    QFile::remove(path);
    if (signedIn) {
      QFile token(path); QVERIFY(token.open(QIODevice::WriteOnly));
      token.write(R"({"client_id":"id","access_token":"access","refresh_token":"refresh","expires_at":4000000000})");
      token.close(); QVERIFY(token.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
    }
    std::atomic<int> zaks{0}, lookups{0}, recordingTokens{0};
    zc::OAuthOptions options; options.token_path = path.toStdString();
    auto oauth = std::make_shared<zc::OAuthClient>(zc::SdkCredentials{"id", "secret"}, options,
      [&](const zc::OAuthHttpRequest& request) -> zc::OAuthHttpResponse {
        if (request.url.ends_with("/meetings/123456789/jointoken/local_recording")) {
          ++recordingTokens; return {200, R"({"token":"local-recording-token","expire_in":120})"};
        }
        if (request.url.ends_with("/zak")) {
          ++zaks;
          if (zakResult == 403) return {403, R"({"code":200,"message":"ZAK denied"})"};
          return {200, zakResult == 204 ? R"({"token":""})" : R"({"token":"fresh-guest-zak"})"};
        }
        if (request.url.find("/meetings?") != std::string::npos) return {200, R"({"meetings":[]})"};
        if (request.url.find("/meetings/") != std::string::npos) {
          ++lookups; return {200, R"({"host_id":"other","status":"started"})"};
        }
        return {200, R"({"id":"me","display_name":"Account Identity"})"};
      });
    AppController controller(true, nullptr, oauth);
    if (signedIn) QTRY_COMPARE(controller.authState(), QString("Signed in"));
    const bool authenticated = signedIn && zakResult == 200;
    // Repeated joins must each obtain a fresh ZAK, not reuse the first one.
    for (int attempt = 1; attempt <= 2; ++attempt) {
      controller.join("123456789", "", "Guest Name", true, true);
      QTRY_VERIFY(controller.inMeeting());
      QCOMPARE(zaks.load(), signedIn ? attempt : 0);
      QCOMPARE(lookups.load(), signedIn ? attempt : 0);
      // Not hosting: a fresh local-recording join token per join (120 s validity).
      QCOMPARE(recordingTokens.load(), signedIn ? attempt : 0);
      QTRY_VERIFY(!controller.participants().isEmpty());
      QCOMPARE(controller.participants().front().toMap().value("name").toString(),
               authenticated ? QString("Account Identity") : QString("Guest Name"));
      QFile log(config_.path() + "/omaroom/logs/latest"); QVERIFY(log.open(QIODevice::ReadOnly));
      const auto contents = log.readAll();
      QVERIFY(contents.contains(authenticated ? "Join (fake): ZAK length=15 meeting_owned=false"
                                              : "Join (fake): ZAK length=0 meeting_owned=false"));
      QCOMPARE(contents.contains("[join] route join, authenticated (ZAK length=15)"), authenticated);
      QCOMPARE(contents.contains("falling back to plain join:"), signedIn && !authenticated);
      if (signedIn && zakResult == 403) QVERIFY(contents.contains("HTTP 403"));
      if (signedIn && zakResult == 204) QVERIFY(contents.contains("Required OAuth response field is empty"));
      QVERIFY(!contents.contains("fresh-guest-zak"));
      QVERIFY(!contents.contains("local-recording-token"));  // value never logged
      QCOMPARE(contents.contains("local-recording join token received (value withheld)"), signedIn);
      QVERIFY(!contents.contains("route start-as-host"));
      QVERIFY(!contents.contains("route join-as-owner"));
      controller.leave();
      QTRY_COMPARE(controller.meetingState(), QString("Meeting ended"));
    }
  }
  void canceledLinkDiscardsLateZak_data() {
    QTest::addColumn<bool>("disableSetting");
    QTest::newRow("cancel") << false;
    QTest::newRow("disable-setting") << true;
  }
  void canceledLinkDiscardsLateZak() {
    QFETCH(bool, disableSetting);
    const auto path = config_.path() + "/cancel-token.json";
    QFile token(path); QVERIFY(token.open(QIODevice::WriteOnly));
    token.write(R"({"client_id":"id","access_token":"access","refresh_token":"refresh","expires_at":4000000000})");
    token.close(); QVERIFY(token.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
    std::atomic<bool> fetching{false}, finished{false};
    zc::OAuthOptions options; options.token_path = path.toStdString();
    auto oauth = std::make_shared<zc::OAuthClient>(zc::SdkCredentials{"id", "secret"}, options,
      [&](const zc::OAuthHttpRequest& request) -> zc::OAuthHttpResponse {
        if (request.url.ends_with("/zak")) { fetching = true; QThread::msleep(200); finished = true; return {200, R"({"token":"late-zak"})"}; }
        if (request.url.find("/meetings/") != std::string::npos) return {200, R"({"host_id":"me","status":"waiting"})"};
        return {200, R"({"id":"me","display_name":"Cancel User"})"};
      });
    AppController controller(true, nullptr, oauth, true);
    controller.launchLink("https://zoom.us/j/123456789?pwd=link-pass");
    QTRY_VERIFY(fetching.load());
    if (disableSetting) controller.setJoinLinksImmediately(false);
    else controller.cancelLinkJoin();
    QTRY_VERIFY(finished.load());
    QTest::qWait(40);
    QVERIFY(!controller.inMeeting()); QVERIFY(!controller.linkConnecting());
    QFile log(config_.path() + "/omaroom/logs/latest"); QVERIFY(log.open(QIODevice::ReadOnly));
    QVERIFY(!log.readAll().contains("phase=Join/Start sent"));
  }
  void reconnectResumesDemandChanges() {
    AppController controller(true);
    controller.join("123456789", "", "Demand recovery", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QObject tile;
    controller.setVideoDemand(&tile, 2, QSize(640, 360));
    auto logContains = [&](const char* text) {
      QFile log(config_.path() + "/omaroom/logs/latest");
      return log.open(QIODevice::ReadOnly) && log.readAll().contains(text);
    };
    QTRY_VERIFY(logContains("user=2 class=360p"));
    controller.on_state(zc::MeetingState::Reconnecting, "Reconnecting");
    QTRY_VERIFY(!controller.inMeeting());
    controller.setVideoDemand(&tile, 2, QSize(1920, 1080));
    QTest::qWait(600);
    QVERIFY(!logContains("user=2 class=720p"));
    // The aggregate receive budget caps this 1080p-sized tile at 720p.
    controller.on_state(zc::MeetingState::InMeeting, "Connected");
    QTRY_VERIFY(logContains("user=2 class=720p"));
    controller.removeVideoDemand(&tile);
    controller.leave();
  }
  void capacityRefusalShrinksBudget() {
    // 2026-12-04: with eight remote cameras the SDK refused newcomers even at
    // 90p, and lowering only the refused stream never admitted them.
    qputenv("OMAROOM_PERF_SCENARIO", "eleven");
    qputenv("OMAROOM_FAKE_RAW_UNITS", "72");
    AppController controller(true);
    controller.join("123456789", "", "Capacity", true, true);
    QTRY_VERIFY(controller.inMeeting());
    std::vector<std::unique_ptr<QObject>> tiles;
    for (unsigned id=2;id<=9;++id) {
      tiles.push_back(std::make_unique<QObject>());
      controller.setVideoDemand(tiles.back().get(), id, QSize(1280, 720));
    }
    auto log = [&] {
      QFile file(config_.path() + "/omaroom/logs/latest");
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QTRY_VERIFY_WITH_TIMEOUT(log().contains("video-budget] units=68 reason=refused"), 10000);
    QTRY_VERIFY_WITH_TIMEOUT([&] {
      const auto text = log();
      for (unsigned id=2;id<=9;++id)
        if (!text.contains(QByteArray("fake Raw ready user=") + QByteArray::number(id) + " ")) return false;
      return true;
    }(), 15000);
    QVERIFY(!log().contains("video-budget] units=56"));  // one step was enough
    for (auto& tile : tiles) controller.removeVideoDemand(tile.get());
    controller.leave();
    qunsetenv("OMAROOM_FAKE_RAW_UNITS");
    qunsetenv("OMAROOM_PERF_SCENARIO");
  }
  void audioPaneFollowsDeviceCallbacks() {
    qputenv("OMAROOM_FAKE_SCENARIO", "devices");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    controller.join("123456789", "", "Devices", true, true);
    QTRY_VERIFY(controller.inMeeting());
    // Fake lists mirror the laptop: the Wave XLR is the system default until unplugged.
    const QString wave("alsa_input.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo");
    const QString waveOut("alsa_output.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo");
    QTRY_COMPARE(controller.selectedMicrophone(), QString("alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source"));
    QCOMPARE(controller.selectedSpeaker(), QString("omarchy_speaker_tuning"));
    QTRY_VERIFY(controller.cameras().isEmpty());
    QVERIFY(controller.inMeeting());
    QTRY_COMPARE(controller.selectedMicrophone(), wave);
    QCOMPARE(controller.selectedSpeaker(), waveOut);
    QTRY_VERIFY(!controller.cameras().isEmpty());
    controller.leave();
  }
  void ownerRetryGetsFreshZak() {
    const auto path = config_.path() + "/retry-token.json";
    QFile token(path); QVERIFY(token.open(QIODevice::WriteOnly));
    token.write(R"({"client_id":"id","access_token":"access","refresh_token":"refresh","expires_at":4000000000})");
    token.close(); QVERIFY(token.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
    std::atomic<int> zakCalls{0};
    zc::OAuthOptions options; options.token_path = path.toStdString();
    auto oauth = std::make_shared<zc::OAuthClient>(zc::SdkCredentials{"id", "secret"}, options,
      [&](const zc::OAuthHttpRequest& request) -> zc::OAuthHttpResponse {
        if (request.url.ends_with("/zak")) { ++zakCalls; return {200, R"({"token":"fresh-test-zak"})"}; }
        if (request.url.find("/meetings?") != std::string::npos) return {200, R"({"meetings":[]})"};
        if (request.url.find("/meetings/") != std::string::npos) return {200, R"({"host_id":"me","status":"waiting"})"};
        return {200, R"({"id":"me","display_name":"Test"})"};
      });
    qputenv("OMAROOM_FAKE_SCENARIO", "reconnect-fail");
    AppController controller(true, nullptr, oauth);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QTRY_COMPARE(controller.authState(), QString("Signed in"));
    controller.checkMeetingOwnership("123456789");
    QTRY_COMPARE(controller.meetingOwnership(), QString("You host this meeting"));
    QCOMPARE(zakCalls.load(), 0);
    controller.join("123456789", "", "Owner", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(controller.canRetry());
    controller.retryMeeting();
    QTRY_VERIFY(controller.inMeeting());
    QCOMPARE(zakCalls.load(), 2);
    QFile log(config_.path() + "/omaroom/logs/latest");
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto contents = log.readAll();
    QCOMPARE(contents.count("route start-as-host"), 2);
    QVERIFY(!contents.contains("fresh-test-zak"));
    controller.leave();
  }
  void tokenFailureDoesNotLeaveMeeting() {
    const auto path = config_.path() + "/maintenance.json";
    QFile token(path); QVERIFY(token.open(QIODevice::WriteOnly));
    token.write(R"({"client_id":"id","access_token":"access","refresh_token":"refresh","expires_at":4000})");
    token.close(); QVERIFY(token.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
    std::atomic<int64_t> now{1000};
    std::atomic<int> zakCalls{0}, refreshCalls{0};
    zc::OAuthOptions options; options.token_path = path.toStdString();
    options.wall_seconds = [&] { return now.load(); };
    options.boot_seconds = [&] { return now.load(); };
    auto oauth = std::make_shared<zc::OAuthClient>(zc::SdkCredentials{"id", "secret"}, options,
      [&](const zc::OAuthHttpRequest& request) -> zc::OAuthHttpResponse {
        if (request.method == "POST") { ++refreshCalls; return {400, R"({"error":"invalid_grant"})"}; }
        if (request.url.ends_with("/zak")) { ++zakCalls; return {200, R"({"token":"dummy"})"}; }
        if (request.url.find("/meetings?") != std::string::npos) return {200, R"({"meetings":[]})"};
        return {200, R"({"id":"me","display_name":"Test"})"};
      });
    AppController controller(true, nullptr, oauth);
    QTRY_COMPARE(controller.authState(), QString("Signed in"));
    controller.join("123456789", "", "Test", true, true);
    QTRY_VERIFY(controller.inMeeting());
    now = 5000;
    controller.maintainToken();
    QTRY_VERIFY(!controller.tokenNotice().isEmpty());
    QVERIFY(controller.inMeeting());
    QVERIFY(!controller.participants().isEmpty());
    QCOMPARE(zakCalls.load(), 1);
    QCOMPARE(refreshCalls.load(), 1);
    controller.leave();
  }
  void reconnectKeepsTilesAndRetry() {
    qputenv("OMAROOM_FAKE_SCENARIO", "reconnect-fail");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    controller.join("123456789", "", "Recovery", true, true);
    QTRY_VERIFY(controller.inMeeting());
    const auto count = controller.participants().size();
    QTRY_COMPARE(controller.meetingState(), QString("Reconnecting"));
    QVERIFY(controller.meetingVisible());
    QCOMPARE(controller.participants().size(), count);
    QVERIFY(controller.recoveryBanner().contains("Please wait"));
    QTRY_VERIFY(controller.canRetry());
    QVERIFY(!controller.meetingVisible());
    controller.retryMeeting();
    QTRY_VERIFY(controller.inMeeting());
    QCOMPARE(controller.meetingId(), QString("123456789"));
    controller.leave();
  }
  void smallSelfPreferencesAndSpeakerFallback() {
    QSettings file(omaroom::settingsPath(),QSettings::IniFormat);
    file.remove("video/selfViewCollapsed"); file.remove("video/gallerySelfView"); file.sync();
    {
      AppController c(true);
      QCOMPARE(c.gallerySelfView(),"small"); QVERIFY(!c.selfViewCollapsed());
      c.setGallerySelfView("equal"); c.setGallerySelfView("invalid");
      c.setSelfViewCollapsed(true);
      c.on_state(zc::MeetingState::InMeeting,"speaker snapshot");
      c.on_participants({{1,"Self",true},{2,"Ada"},{3,"Grace"}});
      QTRY_COMPARE(c.speakerStageUser(),2U);
      c.on_active_speaker(1); QTRY_COMPARE(c.activeSpeaker(),1U);
      QCOMPARE(c.speakerStageUser(),2U);
      c.on_active_speaker(3); QTRY_COMPARE(c.speakerStageUser(),3U);
      c.on_active_speaker(1); QTRY_COMPARE(c.activeSpeaker(),1U);
      QCOMPARE(c.speakerStageUser(),3U);
      c.on_participants({{1,"Self",true},{2,"Ada"}});
      QTRY_COMPARE(c.speakerStageUser(),2U);
      c.on_participants({{1,"Self",true}}); QTRY_COMPARE(c.speakerStageUser(),1U);
      c.on_state(zc::MeetingState::Ended,"reset"); QTRY_VERIFY(!c.inMeeting());
      QVERIFY(c.selfViewCollapsed()); QCOMPARE(c.gallerySelfView(),"equal");
    }
    AppController restored(true);
    QVERIFY(restored.selfViewCollapsed()); QCOMPARE(restored.gallerySelfView(),"equal");
    restored.setSelfViewCollapsed(false); restored.setGallerySelfView("small");
  }
  void shareFilmstripPositionPersistence() {
    QSettings file(omaroom::settingsPath(), QSettings::IniFormat);
    file.remove("share/filmstripPosition"); file.sync();
    {
      AppController controller(true);
      QCOMPARE(controller.shareFilmstripPosition(), "top");
      QSignalSpy changed(&controller, &AppController::shareFilmstripPositionChanged);
      controller.setShareFilmstripPosition("bottom");
      QCOMPARE(controller.shareFilmstripPosition(), "bottom");
      QCOMPARE(changed.size(), 1);
      controller.setShareFilmstripPosition("bottom");
      controller.setShareFilmstripPosition("invalid");
      QCOMPARE(controller.shareFilmstripPosition(), "bottom");
      QCOMPARE(changed.size(), 1);
    }
    {
      AppController controller(true);
      QCOMPARE(controller.shareFilmstripPosition(), "bottom");
      controller.setShareFilmstripPosition("top");
    }
    {
      AppController controller(true);
      QCOMPARE(controller.shareFilmstripPosition(), "top");
    }
    file.setValue("share/filmstripPosition", "invalid"); file.sync();
    {
      AppController controller(true);
      QCOMPARE(controller.shareFilmstripPosition(), "top");
    }
    file.remove("share/filmstripPosition"); file.sync();
  }
  void selfSharePreviewPersistence() {
    {
      AppController controller(true);
      QCOMPARE(controller.selfSharePreview(), "thumbnail");
      controller.setSelfSharePreview("full");
      QCOMPARE(controller.selfSharePreview(), "full");
      controller.setSelfSharePreview("invalid");
      QCOMPARE(controller.selfSharePreview(), "full");
    }
    {
      AppController controller(true);
      QCOMPARE(controller.selfSharePreview(), "full");
      controller.setSelfSharePreview("none");
    }
    {
      AppController controller(true);
      QCOMPARE(controller.selfSharePreview(), "none");
      controller.setSelfSharePreview("thumbnail");
    }
    AppController controller(true);
    QCOMPARE(controller.selfSharePreview(), "thumbnail");
  }
  void meetingsWorkerAndCache() {
    omaroom::MeetingCache cached;
    cached.entries.push_back({"123456789", "Cached meeting", "2099-09-26T12:00:00Z", "https://zoom.us/j/123456789", "", true, 30});
    QVERIFY(omaroom::writeMeetingCache(cached));
    QCOMPARE(omaroom::readMeetingCache().entries.size(), size_t(1));
    const auto cachePath = config_.path() + "/omaroom/upcoming.json";
    QCOMPARE(QFile::permissions(cachePath) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther), QFile::Permissions{});
    const auto tokenPath = config_.path() + "/tokens/oauth.json";
    QVERIFY(QDir().mkpath(config_.path() + "/tokens"));
    QFile tokens(tokenPath);
    QVERIFY(tokens.open(QIODevice::WriteOnly));
    tokens.write(R"({"client_id":"test-client","access_token":"test-access","refresh_token":"test-refresh","expires_at":4000000000})");
    tokens.close();
    tokens.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    struct State { std::atomic<bool> wrongThread{false}, fail{false}; std::atomic<int> calls{0}; };
    const auto state = std::make_shared<State>();
    const auto guiThread = QThread::currentThread();
    zc::OAuthOptions options; options.token_path = tokenPath.toStdString();
    auto oauth = std::make_shared<zc::OAuthClient>(zc::SdkCredentials{"test-client", "test-secret"}, options,
      [state, guiThread](const zc::OAuthHttpRequest& request) -> zc::OAuthHttpResponse {
        if (QThread::currentThread() == guiThread) state->wrongThread = true;
        ++state->calls;
        QThread::msleep(200);
        if (state->fail) throw std::runtime_error("Synthetic offline failure");
        if (request.url.ends_with("/zak")) return {200, R"({"token":"test-zak"})"};
        if (request.url.ends_with("/users/me")) return {200, R"({"id":"test-user","display_name":"Test"})"};
        if (request.url.find("/users/me/meetings?") != std::string::npos)
          return {200, R"({"meetings":[{"id":987654321,"topic":"Fresh meeting","type":2,"start_time":"2099-09-26T12:00:00Z"}]})"};
        if (request.url.find("/meetings/") != std::string::npos) return {404, R"({"code":3001,"message":"Meeting does not exist"})"};
        throw std::runtime_error("Unexpected per-meeting request");
      });
    AppController controller(true, nullptr, oauth, true);
    QVERIFY(controller.meetingsUpdating());
    QVERIFY(controller.upcomingMeetings().isEmpty());
    QTest::qWait(30);
    QCOMPARE(state->calls.load(), 0); // No cache/network startup before first paint release.
    controller.startBackgroundServices();
    QTRY_COMPARE(controller.upcomingMeetings().size(), 1);
    QCOMPARE(controller.upcomingMeetings()[0].toMap()["topic"].toString(), "Cached meeting");
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; });
    heartbeat.start();
    QTRY_COMPARE(controller.authState(), "Signed in");
    QTRY_VERIFY(!controller.meetingsBusy());
    QVERIFY(ticks >= 20);
    QVERIFY(!state->wrongThread);
    QCOMPARE(controller.upcomingMeetings()[0].toMap()["topic"].toString(), "Fresh meeting");
    QCOMPARE(omaroom::readMeetingCache().entries[0].topic, "Fresh meeting");
    const int before = state->calls;
    const int previousTicks = ticks;
    QElapsedTimer refreshTime; refreshTime.start();
    controller.refreshMeetings();
    QVERIFY(refreshTime.elapsed() < 100);
    QTest::qWait(50);
    QVERIFY(ticks > previousTicks);
    QVERIFY(controller.meetingsBusy());
    controller.refreshMeetings(); // Coalesce overlapping refresh requests.
    QVERIFY(controller.meetingsBusy());
    QTRY_VERIFY(!controller.meetingsBusy());
    QCOMPARE(state->calls.load()-before, 2); // Profile + one page, no row fanout.
    controller.checkMeetingOwnership("123456789");
    QTRY_VERIFY(!controller.ownershipChecking());
    QCOMPARE(controller.meetingOwnership(), "Not on your Zoom account. Omaroom can't join other accounts' meetings yet.");
    QCOMPARE(controller.browserJoinUrl(), "https://app.zoom.us/wc/join/123456789");
    controller.checkMeetingOwnership("");
    QVERIFY(controller.browserJoinUrl().isEmpty());
    state->fail = true;
    controller.refreshMeetings();
    QTRY_VERIFY(!controller.meetingsBusy());
    QVERIFY(!controller.meetingsDetail().isEmpty());
    QCOMPARE(controller.upcomingMeetings()[0].toMap()["topic"].toString(), "Fresh meeting");
    QCOMPARE(omaroom::readMeetingCache().entries[0].topic, "Fresh meeting");
    state->fail = false;
    controller.refreshMeetings();
    QVERIFY(controller.meetingsBusy());
    controller.startListedMeeting("987654321", "Cached host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QVERIFY(!controller.meetingsBusy());
    QTest::qWait(500); // Stale list completion must not restore busy state.
    QVERIFY(!controller.meetingsBusy());
    auto closing = std::make_unique<AppController>(true, nullptr, oauth);
    QTRY_COMPARE(closing->authState(), "Signed in");
    QVERIFY(closing->meetingsBusy());
    closing.reset(); // Outstanding list worker must never dereference the receiver.
    QTest::qWait(500);
    omaroom::removeMeetingCache();
  }
  void meetingIdValidation() {
    AppController controller(true);
    for (const auto& input : {"", "123", "123456789012", "https://example.com/j/123456789"}) {
      QVERIFY(!controller.parseMeetingInput(input).value("valid").toBool());
      controller.checkMeetingOwnership(input);
      QVERIFY(!controller.ownershipChecking());
      QVERIFY(controller.meetingOwnership().isEmpty());
    }
    QVERIFY(controller.parseMeetingInput("123 456 789").value("valid").toBool());
    QVERIFY(controller.parseMeetingInput("https://zoom.us/j/12345678901?pwd=demo").value("valid").toBool());
  }
  void shareStateComesFromClient() {
    AppController controller(true);
    controller.join("123456789", "", "Share host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QVERIFY(!controller.sharing());
    controller.toggleShare();
    QVERIFY(controller.shareSheetOpen());
    controller.confirmShare();
    // The command cannot update the UI until the queued client callback runs.
    QVERIFY(!controller.sharing());
    QTRY_VERIFY(controller.selfSharing());
    QTRY_COMPARE(controller.shareUser(), 0U);
    VideoFrame frame;
    QTRY_VERIFY(controller.takeFrame(controller.selfUser(), zc::StreamKind::Share, 0, &frame));
    const auto sequence = frame.sequence;
    QTRY_VERIFY(controller.takeFrame(controller.selfUser(), zc::StreamKind::Share, sequence, &frame));
    controller.toggleShare();
    QVERIFY(controller.shareSheetOpen());
    controller.cancelShare(); controller.closeShareSheet();
    QVERIFY(controller.sharing());
    QTRY_VERIFY(!controller.sharing());
    QVERIFY(!controller.shareNote().isEmpty());
    QVERIFY(!controller.selfSharing());
    QVERIFY(!controller.takeFrame(controller.selfUser(), zc::StreamKind::Share, 0, &frame));
    controller.on_share_state(zc::ShareState::PickerOpen, "Choosing a screen…");
    QTRY_VERIFY(controller.sharePickerOpen());
    QCOMPARE(controller.shareNote(), QString::fromUtf8("Choosing a screen…"));
    controller.on_share_state(zc::ShareState::Idle, "Screen share cancelled");
    QTRY_VERIFY(!controller.sharing());
    QCOMPARE(controller.shareNote(), QString("Screen share cancelled"));
    controller.toggleShare();
    controller.confirmShare();
    QTRY_VERIFY(controller.sharing());
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
    QVERIFY(!controller.sharing());
  }
  void syntheticAudioLevels() {
    AppController controller(true);
    QTRY_VERIFY(controller.selfAudioLevel() > 0.0F);
    QVERIFY(controller.micMuted());
    controller.join("123456789", "", "Meter", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(controller.selfAudioLevel() > 0.0F);
    QTRY_VERIFY(controller.audioLevels().value("1").toFloat() > 0.0F);
    const float first = controller.selfAudioLevel();
    QTRY_VERIFY(controller.selfAudioLevel() != first);
    QVERIFY(controller.micMuted());
    QTRY_VERIFY(controller.audioLevels().value("2").toFloat() > 0.0F ||
                controller.audioLevels().value("3").toFloat() > 0.0F ||
                controller.audioLevels().value("4").toFloat() > 0.0F);
    controller.leave();
    QTRY_COMPARE(controller.meetingState(), "Meeting ended");
    QCOMPARE(controller.selfAudioLevel(), 0.0F);
    QVERIFY(controller.audioLevels().isEmpty());
    controller.on_audio_level(0, 5.0F);
    QTRY_COMPARE(controller.selfAudioLevel(), 1.0F);
    controller.on_audio_level(0, std::numeric_limits<float>::quiet_NaN());
    QTRY_COMPARE(controller.selfAudioLevel(), 0.0F);
    controller.on_audio_level(0, 0.8F);
    QTRY_COMPARE(controller.selfAudioLevel(), 0.8F);
    QTRY_COMPARE(controller.selfAudioLevel(), 0.0F); // Missing samples decay.
  }
  void meetingParser_data() {
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("id");
    QTest::addColumn<QString>("pwd");
    QTest::newRow("id") << "123 456 789" << "123456789" << "";
    QTest::newRow("zoommtg-confno") << "zoommtg://zoom.us/join?confno=123456789&pwd=demo" << "123456789" << "demo";
    QTest::newRow("zoomus-confno") << "zoomus://zoom.us/join?pwd=demo&confno=987654321" << "987654321" << "demo";
    QTest::newRow("meetingId-alias") << "zoomus://zoom.us/join?meetingId=123456789" << "123456789" << "";
    QTest::newRow("https-j-query") << "https://us02web.zoom.us/j/123456789?pwd=Ab%2Bc%2Fd%3D&omn=42" << "123456789" << "Ab+c/d=";
    QTest::newRow("https-root") << "https://zoom.us/j/123456789?pwd=one+two" << "123456789" << "one+two";
    QTest::newRow("wrong-host") << "https://zoom.us.example.com/j/123456789?pwd=demo" << "" << "";
    QTest::newRow("bad-id") << "zoommtg://zoom.us/join?confno=abc&pwd=demo" << "" << "";
  }
  void meetingParser() {
    QFETCH(QString, input);
    QFETCH(QString, id);
    QFETCH(QString, pwd);
    AppController controller(true);
    const auto result = controller.parseMeetingInput(input);
    QCOMPARE(result["valid"].toBool(), !id.isEmpty());
    QCOMPARE(result["meetingId"].toString(), id);
    QCOMPARE(result["passcode"].toString(), pwd);
    QVERIFY(!controller.inMeeting());
  }
  void waitingAdmission_data() {
    QTest::addColumn<bool>("all");
    QTest::newRow("per-user") << false;
    QTest::newRow("all") << true;
  }
  void waitingAdmission() {
    QFETCH(bool, all);
    AppController controller(true);
    QVERIFY(controller.autoAdmit());
    controller.setAutoAdmit(false);
    controller.join("123456789", "", "Named host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(controller.localIsHost());
    QCOMPARE(controller.waitingRoom().size(), 0);
    QTest::qWait(1000);
    QCOMPARE(controller.waitingRoom().size(), 0); // No early arrival.
    QTRY_COMPARE_WITH_TIMEOUT(controller.waitingRoom().size(), 1, 6000);
    QCOMPARE(controller.waitingRoom()[0].toMap()["name"].toString(), "Waiting guest");
    if (all) controller.admitAll();
    else controller.admit(controller.waitingRoom()[0].toMap()["id"].toUInt());
    QTRY_COMPARE(controller.waitingRoom().size(), 0);
    QTRY_COMPARE(controller.participants().size(), 5);
    controller.admitAll(); // Repeated admission must not duplicate participants.
    QTest::qWait(50);
    QCOMPARE(controller.participants().size(), 5);
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
    QCOMPARE(controller.waitingRoom().size(), 0);
  }
  void autoAdmitAndPersistence() {
    {
      AppController controller(true);
      controller.setAutoAdmit(false);
    }
    AppController controller(true);
    QVERIFY(!controller.autoAdmit());
    controller.join("123456789", "", "Host", true, true);
    QTRY_COMPARE_WITH_TIMEOUT(controller.waitingRoom().size(), 1, 6500);
    controller.setAutoAdmit(true); // Enabling admits the current queue too.
    QTRY_COMPARE(controller.participants().size(), 5);
    QTRY_COMPARE(controller.waitingRoom().size(), 0);
    controller.leave();
    QTRY_COMPARE(controller.meetingState(), "Meeting ended");
    controller.join("123456789", "", "Host", true, true);
    QTRY_COMPARE_WITH_TIMEOUT(controller.participants().size(), 5, 6500);
    QCOMPARE(controller.waitingRoom().size(), 0);
    QVERIFY(QSettings(config_.path() + "/omaroom/settings.ini", QSettings::IniFormat)
                .value("waitingRoom/autoAdmit").toBool());
  }
  void cameraStateAndErrors() {
    AppController controller(true);
    QTRY_COMPARE(controller.cameras().size(), 1);
    QVERIFY(controller.cameras()[0].toMap()["selected"].toBool());
    controller.selectCamera("missing");
    QTRY_VERIFY(controller.cameraError().contains("Unknown camera"));
    controller.selectCamera("synthetic");
    QTRY_VERIFY(controller.cameraError().isEmpty());
    controller.join("123456789", "", "Camera", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QTest::qWait(100);
    QVERIFY(!controller.videoOn());
    controller.toggleVideo();
    QVERIFY(!controller.videoOn()); // Request cannot optimistically change state.
    QTRY_VERIFY(controller.videoOn());
    controller.toggleVideo();
    QVERIFY(controller.videoOn());
    QTRY_VERIFY(!controller.videoOn());
    controller.on_error("UnmuteVideo failed: device busy (SDKError=1)");
    QTRY_VERIFY(controller.cameraError().contains("device busy"));
    QVERIFY(controller.inMeeting());
    QVERIFY(!controller.videoOn());
    controller.leave();
    QTRY_VERIFY(controller.cameraError().isEmpty());
  }
  void initialMediaWaitsForAudio() {
    QFile log(config_.path() + "/omaroom/logs/latest");
    log.remove();
    AppController controller(true);
    const auto applications = [&log]() -> qsizetype {
      if (!log.open(QIODevice::ReadOnly)) return 0;
      const auto count = log.readAll().count("Audio connected; applying initial");
      log.close();
      return count;
    };
    bool sawInitialParticipants = false;
    connect(&controller, &AppController::participantsChanged, &controller, [&] {
      if (!sawInitialParticipants && !controller.participants().isEmpty()) {
        sawInitialParticipants = true;
        QCOMPARE(applications(), 0); // InMeeting and participants alone aren't audio readiness.
      }
    });
    controller.join("123456789", "", "Host", true, true);
    QTRY_VERIFY(sawInitialParticipants);
    QTRY_COMPARE(applications(), 1);
    controller.on_audio_connected(true);
    controller.on_state(zc::MeetingState::Reconnecting, "reconnecting");
    controller.on_state(zc::MeetingState::InMeeting, "restored");
    controller.on_audio_connected(true);
    QTest::qWait(50);
    QCOMPARE(applications(), 1); // Never reset the user's controls on reconnection.
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
    controller.on_audio_connected(true); // Late callback after leave cannot apply media.
    QTest::qWait(50);
    QCOMPARE(applications(), 1);
  }
  void hostedDisplayNameAndMedia() {
    AppController controller(true);
    controller.signIn(); // Synthetic identity only.
    QTRY_COMPARE(controller.authState(), "Signed in");
    controller.checkMeetingOwnership("123456789");
    QTRY_COMPARE(controller.meetingOwnership(), "You host this meeting");
    controller.join("123456789", "", "Real display name", false, false);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(!controller.participants().isEmpty());
    const auto self = controller.participants()[0].toMap();
    QCOMPARE(self["name"].toString(), controller.signedInName());
    QVERIFY(self["host"].toBool());
    QVERIFY(self["videoOn"].toBool());
    QVERIFY(!self["muted"].toBool());
    // Later SDK self state is authoritative for the controls too.
    controller.on_participants({{1, "Renamed self", true, false, true, true, false}});
    QTRY_COMPARE(controller.participants()[0].toMap()["name"].toString(), "Renamed self");
    QVERIFY(controller.micMuted());
    QVERIFY(!controller.videoOn());
  }
  void selfPreviewAliasesAndRestart() {
    AppController controller(true);
    controller.on_participants({{42, "Self", true}});
    const uint8_t y[] = {90, 90, 90, 90};
    const uint8_t uv[] = {128};
    zc::Frame input{2, 2, y, uv, uv, 2, 1, 0, 0};
    VideoFrame frame;
    quint64 sequence = 0;
    for (const auto id : {0U, 1U, 42U}) {
      controller.on_frame(id, zc::StreamKind::Preview, input);
      QVERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
      sequence = frame.sequence;
      QCOMPARE(frame.y[0], char(90));
      controller.on_stream_end(id, zc::StreamKind::Preview);
      QVERIFY(!controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
    }
    controller.on_frame(42, zc::StreamKind::Video, input);
    QVERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
    controller.on_frame(7, zc::StreamKind::Video, input);
    QVERIFY(controller.takeFrame(7, zc::StreamKind::Video, 0, &frame));
  }
  void resetOnTerminal_data() {
    QTest::addColumn<int>("terminal");
    QTest::newRow("leave") << 0;
    QTest::newRow("ended") << 1;
    QTest::newRow("failed") << 2;
  }
  void microphoneClipThreshold() {
    AppController controller(true);
    controller.leave();
    controller.on_microphone_levels(0, 0.7F, 1.0F, -3.0F);
    QCoreApplication::processEvents();
    QVERIFY(!controller.selfAudioClipping());
    controller.on_microphone_levels(0, 0.7F, 1.0F, -2.9F);
    QCoreApplication::processEvents();
    QVERIFY(controller.selfAudioClipping());
    QCOMPARE(controller.selfAudioPeak(), 1.0F);
    controller.on_microphone_levels(0, 0.7F, 1.0F, -6.0F);
    QCoreApplication::processEvents();
    QVERIFY(!controller.selfAudioClipping());
  }
  void silentMetersAndCoalescing() {
    qputenv("OMAROOM_PERF_SILENT", "1");
    AppController controller(true);
    QSignalSpy changed(&controller, &AppController::audioLevelsChanged);
    QTest::qWait(250);
    QCOMPARE(changed.count(), 0);
    // Callback bursts (including identical levels) publish at most 10 Hz.
    for (int i = 0; i < 50; ++i) controller.on_audio_levels(0, 0.5F, 0.7F);
    QTest::qWait(50);
    QCOMPARE(changed.count(), 0);
    QTest::qWait(70);
    QVERIFY(changed.count() <= 1);
    QTRY_COMPARE(controller.selfAudioLevel(), 0.0F);
    QTest::qWait(150);
    changed.clear();
    QTest::qWait(300);
    QCOMPARE(changed.count(), 0);
    qunsetenv("OMAROOM_PERF_SILENT");
  }
  void videoDemand() {
    QCOMPARE(zc::tile_video_resolution(240,130,1080),90U); // Large shrink bypasses adjacent-class hysteresis.
    QCOMPARE(zc::tile_video_resolution(1500,800),720U);
    QCOMPARE(zc::tile_video_resolution(1500,800,720),720U);
    QCOMPARE(zc::tile_video_resolution(1700,950,720),1080U);
    QCOMPARE(zc::tile_video_resolution(1600,850,1080),1080U); // Downgrade hysteresis.
    QCOMPARE(zc::tile_video_resolution(1280,720,1080),720U);
    QCOMPARE(zc::video_resolution(160, 90), 90U);
    QCOMPARE(zc::video_resolution(320, 180), 180U);
    QCOMPARE(zc::video_resolution(640, 360), 360U);
    QCOMPARE(zc::video_resolution(1280, 720), 720U);
    QCOMPARE(zc::video_resolution(4000, 3000), 1080U);
    QCOMPARE(zc::video_resolution(160, 900), 90U); // Portrait tile fits width.
    AppController controller(true);
    QObject tile, secondTile;
    controller.join("123456789", "", "Demand", true, true);
    QTRY_VERIFY(controller.inMeeting());
    VideoFrame frame;
    QTest::qWait(600);
    QVERIFY(!controller.takeFrame(2, zc::StreamKind::Video, 0, &frame));
    controller.setVideoDemand(&tile, 2, {320, 180});
    // First demand/resume is immediate; only class changes debounce.
    QTRY_VERIFY(controller.takeFrame(2, zc::StreamKind::Video, 0, &frame));
    controller.setVideoDemand(&secondTile, 2, {1280, 720});
    controller.removeVideoDemand(&tile);
    QTest::qWait(700);
    QVERIFY(controller.takeFrame(2, zc::StreamKind::Video, frame.sequence, &frame));
    controller.removeVideoDemand(&secondTile);
    QTRY_VERIFY(!controller.takeFrame(2, zc::StreamKind::Video, 0, &frame));
  }
  void noiseReadback() {
    AppController controller(true);
    QTRY_VERIFY(controller.noiseStatus().contains("Auto"));
    controller.setMediaSetting("noise",4);
    QTRY_VERIFY(controller.noiseStatus().contains("High"));
    controller.setMediaSetting("noise",0);
    QTRY_VERIFY(controller.noiseStatus().contains("original input accepted"));
    QVERIFY(controller.noiseStatus().contains("High")); // Off is not enum zero.
    controller.on_noise_suppression(0,1,3);
    QTRY_VERIFY(controller.noiseStatus().contains("Off not applied"));
    QVERIFY(controller.noiseStatus().contains("Auto"));
  }
  void presentationClock() {
    {
      qputenv("OMAROOM_PRESENT_FPS","0");
      AppController legacy(true);
      QCOMPARE(legacy.presentationPeriodMs(),0.0);  // per-vsync escape hatch
      qunsetenv("OMAROOM_PRESENT_FPS");
    }
    AppController controller(true);
    // Whole refreshes per tick, tick rate >= 30 Hz.
    for (auto [hz,ms]:std::initializer_list<std::pair<double,double>>{{60,33.333},{59.94,33.367},{120,33.333},{75,26.667},{144,27.778},{90,33.333},{30,33.333},{0,33.333}}) {
      controller.setDisplayRefreshRate(hz);
      QVERIFY2(qAbs(controller.presentationPeriodMs()-ms)<0.01,qPrintable(QString::number(hz)));
    }
    controller.setDisplayRefreshRate(60);
    QSignalSpy ready(&controller,&AppController::frameReady);
    QElapsedTimer clock; clock.start();
    QList<qint64> at;
    connect(&controller,&AppController::frameReady,this,[&] { at << clock.nsecsElapsed(); });
    std::vector<uint8_t> pixels(24,128);
    zc::Frame input{4,4,pixels.data(),pixels.data()+16,pixels.data()+20,4,2,0,0};
    for (zc::UserId user=2;user<=10;++user) controller.on_frame(user,zc::StreamKind::Video,input);
    QTRY_COMPARE(ready.size(),9);
    QVERIFY(at.last()-at.first()<2000000);  // nine streams, one tick
    QTest::qWait(5);
    VideoFrame shown;  // Tiles read the frames; unread frames block new copies.
    for (zc::UserId user=2;user<=10;++user) QVERIFY(controller.takeFrame(user,zc::StreamKind::Video,0,&shown));
    for (zc::UserId user=2;user<=10;++user) controller.on_frame(user,zc::StreamKind::Video,input);
    QTRY_COMPARE(ready.size(),18);
    // The next batch waits for the next grid tick instead of the next vsync.
    QVERIFY2(at[9]-at[0]>30000000,qPrintable(QString::number((at[9]-at[0])/1e6)));
    // Hidden window, then shown again: the grid must keep its time base.
    controller.setVideoSuspended(true);
    controller.setVideoSuspended(false);
    QTest::qWait(50);
    for (zc::UserId user=2;user<=10;++user) controller.on_frame(user,zc::StreamKind::Video,input);
    QTRY_COMPARE(ready.size(),27);  // video flows again after resume
  }
  void adaptivePresentationRate() {
    AppController controller(true);
    controller.setDisplayRefreshRate(60);
    QObject first, second;  // stand-ins for two visible video tiles
    controller.setFrameDemand(&first,2,0,QSize(320,180));
    controller.setFrameDemand(&second,3,0,QSize(320,180));
    std::vector<uint8_t> pixels(24,128);
    zc::Frame input{4,4,pixels.data(),pixels.data()+16,pixels.data()+20,4,2,0,0};
    auto feed=[&](int intervalMs,int forMs) {
      QElapsedTimer clock; clock.start();
      while (clock.elapsed()<forMs) {
        VideoFrame shown;
        for (zc::UserId user:{2U,3U}) { controller.on_frame(user,zc::StreamKind::Video,input); controller.takeFrame(user,zc::StreamKind::Video,0,&shown); }
        QTest::qWait(intervalMs);
      }
    };
    QVERIFY(qAbs(controller.presentationPeriodMs()-1000.0/30)<0.01);
    feed(66,4500);  // every visible source at ~15 fps: tick every 4 refreshes
    QVERIFY2(qAbs(controller.presentationPeriodMs()-1000.0/15)<0.01,qPrintable(QString::number(controller.presentationPeriodMs())));
    feed(33,1800);  // speeds back up on the next reading
    QVERIFY2(qAbs(controller.presentationPeriodMs()-1000.0/30)<0.01,qPrintable(QString::number(controller.presentationPeriodMs())));
  }
  void independentFrameNotifications() {
    AppController controller(true);
    QSignalSpy ready(&controller,&AppController::frameReady);
    std::vector<uint8_t> pixels(24,128);
    zc::Frame input{4,4,pixels.data(),pixels.data()+16,pixels.data()+20,4,2,0,0};
    controller.on_frame(2,zc::StreamKind::Video,input);
    QTRY_COMPARE(ready.size(),1);
    QCOMPARE(ready[0][0].toUInt(),2U);
    ready.clear();
    controller.on_frame(3,zc::StreamKind::Video,input);
    controller.on_frame(0,zc::StreamKind::Preview,input);
    QTRY_COMPARE(ready.size(),2);
    QSet<uint> users;
    for (const auto& event:ready) users.insert(event[0].toUInt());
    QCOMPARE(users,QSet<uint>({0,3})); // Remote 2 is not woken by either.
    ready.clear();
    QTest::qWait(150);
    QVERIFY(ready.isEmpty()); // The batch timer stops when no frames arrive.
  }
  void receivePresentation() {
    FrameHub hub;
    const auto key=FrameHub::key(2,zc::StreamKind::Video);
    hub.setPresentationTargets({{key,{4,2}}},true);
    // Padded source rows; a 2x2 checkerboard must average, never alias to black.
    std::vector<uint8_t> y(12*8,99),u(6*4,22),v(6*4,33);
    for (int row=0;row<8;++row) for (int x=0;x<8;++x) y[size_t(row*12+x)]=(x+row)%2?200:0;
    zc::Frame input{8,8,y.data(),u.data(),v.data(),12,6,0,0};
    VideoFrame frame;
    QVERIFY(hub.push(2,zc::StreamKind::Video,input));
    QVERIFY(hub.latest(2,zc::StreamKind::Video,0,&frame));
    QCOMPARE(frame.size,QSize(4,4));
    QCOMPARE(frame.y,QByteArray(16,100));
    QCOMPARE(frame.u,QByteArray(4,22));
    QCOMPARE(frame.v,QByteArray(4,33));
    QCOMPARE(hub.statistics().copiedBytes,quint64(24));
    const auto sequence=frame.sequence;
    // No time cap: consuming a frame immediately admits the next one.
    QVERIFY(hub.push(2,zc::StreamKind::Video,input));
    for (int i=0;i<100;++i) QVERIFY(!hub.push(2,zc::StreamKind::Video,input));
    QCOMPARE(hub.statistics().droppedUnread,quint64(100));
    QVERIFY(hub.push(0,zc::StreamKind::Preview,input));
    QVERIFY(hub.latest(2,zc::StreamKind::Video,sequence,&frame));
    QCOMPARE(hub.statistics().copiedFrames,quint64(3));
    QVERIFY(hub.push(2,zc::StreamKind::Video,input));
    QVERIFY(hub.latest(2,zc::StreamKind::Video,frame.sequence,&frame));
    // A larger duplicate view must prevent the smaller upload.
    hub.setPresentationTargets({{key,{8,8}}},true);
    hub.end(2,zc::StreamKind::Video);
    QVERIFY(hub.push(2,zc::StreamKind::Video,input));
    QVERIFY(hub.latest(2,zc::StreamKind::Video,0,&frame));
    QCOMPARE(frame.size,QSize(8,8));
    // Control keeps original upload dimensions and permits immediate frames.
    hub.setPresentationTargets({{key,{4,2}}},false);
    QVERIFY(hub.push(2,zc::StreamKind::Video,input));
    QVERIFY(hub.latest(2,zc::StreamKind::Video,0,&frame));
    QCOMPARE(frame.size,QSize(8,8));
    FrameHub rotated;
    rotated.setPresentationTargets({{key,{4,8}}},true);
    input.height=4; input.rotation=90;
    QVERIFY(rotated.push(2,zc::StreamKind::Video,input));
    QVERIFY(rotated.latest(2,zc::StreamKind::Video,0,&frame));
    QCOMPARE(frame.size,QSize(8,4)); // Portrait rotation needs all source pixels.
    QCOMPARE(frame.rotation,90);
    FrameHub large;
    large.setPresentationTargets({{key,{640,360}}},true);
    std::vector<uint8_t> hd(1920*1080*3/2,128);
    zc::Frame full{1920,1080,hd.data(),hd.data()+1920*1080,hd.data()+1920*1080*5/4,1920,960,0,0};
    QVERIFY(large.push(2,zc::StreamKind::Video,full));
    QVERIFY(large.latest(2,zc::StreamKind::Video,0,&frame));
    QCOMPARE(frame.size,QSize(960,540));
    QCOMPARE(large.statistics().copiedBytes,quint64(777600));
    QCOMPARE(hd,std::vector<uint8_t>(hd.size(),128)); // Sender's bytes remain intact.
  }
  void qualitySettingsPersist() {
    AppController controller(true);
    QCOMPARE(controller.mediaSettings().value("smoothPlayout").toInt(),1);
    controller.setMediaSetting("smoothPlayout",0);
    QCOMPARE(controller.mediaSettings().value("hd").toInt(),1);
    QCOMPARE(controller.mediaSettings().value("sendFps").toInt(),0);
    QCOMPARE(controller.mediaSettings().value("sendResolution").toInt(),0);
    QCOMPARE(controller.mediaSettings().value("originalSound").toInt(),1);
    QCOMPARE(controller.mediaSettings().value("noise").toInt(),-1);
    QCOMPARE(controller.mediaSettings().value("shareHardware").toInt(),-1);
    controller.setMediaSetting("shareHardware",1);
    controller.setMediaSetting("annotationHardware",0);
    controller.setMediaSetting("sendFps",15);
    controller.setMediaSetting("sendResolution",1080);
    controller.setMediaSetting("receiveClass",180);
    controller.setMediaSetting("pauseOccluded",0);
    controller.setMediaSetting("sendFps",999);
    controller.setMediaSetting("unknown",1);
    QCOMPARE(controller.mediaSettings().value("sendFps").toInt(),15);
    QVERIFY(!controller.mediaSettings().contains("unknown"));
    AppController restored(true);
    QCOMPARE(restored.mediaSettings().value("shareHardware").toInt(),1);
    QCOMPARE(restored.mediaSettings().value("annotationHardware").toInt(),0);
    QCOMPARE(restored.mediaSettings().value("sendResolution").toInt(),1080);
    QCOMPARE(restored.mediaSettings().value("receiveClass").toInt(),180);
    QCOMPARE(restored.mediaSettings().value("pauseOccluded").toInt(),0);
    QCOMPARE(restored.mediaSettings().value("smoothPlayout").toInt(),0);
  }
  void tellRoamSetting() {
    AppController controller(true);
    QVERIFY(controller.tellRoam());  // On by default.
    QSignalSpy changed(&controller, &AppController::tellRoamChanged);
    controller.setTellRoam(false);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(QSettings(config_.path()+"/omaroom/settings.ini",QSettings::IniFormat).value("presence/roam").toBool(),false);
    controller.setTellRoam(true);
    // Without an X display (DISPLAY is cleared for this test) the marker is
    // unavailable; joining and leaving must still work.
    controller.join("123456789","","Roam",false,false);
    QTRY_VERIFY(controller.inMeeting());
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
  }
  void audioOnlyReceive() {
    AppController controller(true);
    controller.setVideoDemand(&controller,2,{640,360});
    controller.join("123456789","","Audio only",false,false);
    QTRY_VERIFY(controller.inMeeting());
    VideoFrame frame;
    QTRY_VERIFY(controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    controller.setAudioOnly(true);
    QVERIFY(controller.videoOn()); // Outgoing camera remains the user's choice.
    QTest::qWait(250);
    QVERIFY(!controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    QVERIFY(controller.inMeeting());
    controller.setVideoSuspended(true);
    controller.setAudioOnly(false);
    QVERIFY(!controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    controller.setVideoSuspended(false);
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(2,zc::StreamKind::Video,0,&frame),250);
    QCOMPARE(QSettings(config_.path()+"/omaroom/settings.ini",QSettings::IniFormat).value("media/audioOnly").toBool(),false);
  }
  void audioOnlyLastsOneCall() {
    const auto path=config_.path()+"/omaroom/settings.ini";
    // An older build saved audio-only; it must not carry into a new session.
    QSettings(path,QSettings::IniFormat).setValue("media/audioOnly",true);
    AppController controller(true);
    QVERIFY(!controller.audioOnly());
    QTRY_VERIFY(!QSettings(path,QSettings::IniFormat).contains("media/audioOnly"));
    controller.setVideoDemand(&controller,2,{640,360});
    controller.join("123456789","","First call",false,false);
    QTRY_VERIFY(controller.inMeeting());
    QSignalSpy changed(&controller,&AppController::audioOnlyChanged);
    controller.setAudioOnly(true);
    QVERIFY(controller.audioOnly());
    QTest::qWait(50);
    QVERIFY(!QSettings(path,QSettings::IniFormat).contains("media/audioOnly"));
    controller.leave();
    QTRY_COMPARE(controller.meetingState(),"Meeting ended");
    QVERIFY(!controller.audioOnly());
    QCOMPARE(changed.count(),2);
    // The next call receives video again.
    controller.join("123456789","","Second call",false,false);
    QTRY_VERIFY(controller.inMeeting());
    VideoFrame frame;
    QTRY_VERIFY(controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    controller.leave();
    QTRY_COMPARE(controller.meetingState(),"Meeting ended");
  }
  void pickerOverridesActivity() {
    const auto signature=qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
    qputenv("HYPRLAND_INSTANCE_SIGNATURE","");
    AppController controller(true);
    controller.join("123456789","","Picker activity",false,false);
    QTRY_VERIFY(controller.inMeeting());
    QQuickWindow window; // Invisible: one-second workspace-hidden debounce.
    WindowActivity activity(&window,&controller);
    QVERIFY(!controller.videoSuspended());
    QTRY_VERIFY_WITH_TIMEOUT(controller.videoSuspended(),1600);
    controller.on_share_state(zc::ShareState::PickerOpen,"Synthetic picker");
    QTRY_VERIFY(controller.sharePickerOpen());
    QVERIFY(!controller.videoSuspended());
    // A confirmed lock and all visibility signals still cannot interrupt a picker.
    QVERIFY(QMetaObject::invokeMethod(&activity,"idleChanged",Qt::DirectConnection,
      Q_ARG(QString,QString("org.freedesktop.login1.Session")),
      Q_ARG(QVariantMap,(QVariantMap{{"IdleHint",true},{"LockedHint",true}})),Q_ARG(QStringList,QStringList{})));
    controller.setVideoSuspended(true,"locked");
    QVERIFY(!controller.videoSuspended());
    QTest::qWait(3200); QVERIFY(!controller.videoSuspended());
    controller.on_share_state(zc::ShareState::Idle,"Picker cancelled");
    QTRY_VERIFY(!controller.sharePickerOpen());
    QVERIFY(controller.videoSuspended()); // Confirmed lock resumes its effect.
    QVERIFY(QMetaObject::invokeMethod(&activity,"idleChanged",Qt::DirectConnection,
      Q_ARG(QString,QString("org.freedesktop.login1.Session")),
      Q_ARG(QVariantMap,(QVariantMap{{"LockedHint",false}})),Q_ARG(QStringList,QStringList{})));
    QVERIFY(!controller.videoSuspended()); // Session idle ignored during a meeting.
    QTest::qWait(500); QVERIFY(!controller.videoSuspended()); // Fresh hidden debounce after picker.
    QTRY_VERIFY_WITH_TIMEOUT(controller.videoSuspended(),1100);
    QFile log(config_.path()+"/omaroom/logs/latest"); QVERIFY(log.open(QIODevice::ReadOnly));
    const auto text=log.readAll();
    QVERIFY(text.contains("suspended reason=workspace-hidden"));
    QVERIFY(text.contains("suspended reason=locked lock_source=logind-LockedHint"));
    QVERIFY(text.contains("resumed reason=locked pause_ms="));
    qputenv("HYPRLAND_INSTANCE_SIGNATURE",signature);
  }
  void floatingMonitorMigration() {
    auto clients=QJsonDocument::fromJson(R"([{"pid":123,"address":"ours","at":[742,66],"size":[1536,851],"floating":true,"monitor":0,"workspace":{"id":1}}])").array();
    auto monitors=QJsonDocument::fromJson(R"([{"id":0,"activeWorkspace":{"id":2},"dpmsStatus":true},{"id":1,"activeWorkspace":{"id":1},"dpmsStatus":true}])").array();
    auto verdict=[&] { return omaroom::visibilityVerdict(clients,monitors,{},123).reason; };
    QVERIFY(verdict().isEmpty()); // stale client monitor while workspace migrated
    auto own=clients[0].toObject(); own["monitor"]=1; clients[0]=own;
    QVERIFY(verdict().isEmpty()); // migration settled
    auto external=monitors[1].toObject(); external["activeWorkspace"]=QJsonObject{{"id",3}}; monitors[1]=external;
    QCOMPARE(verdict(),QString("workspace-hidden")); // floating geometry cannot make a hidden workspace visible
    own["pinned"]=true; clients[0]=own; QVERIFY(verdict().isEmpty());
    external["dpmsStatus"]=false; monitors[1]=external; QCOMPARE(verdict(),QString("workspace-hidden"));
    own["monitor"]=9; clients[0]=own; QVERIFY(verdict().isEmpty()); // unplug/reassignment unknown
    own["monitor"]=1; own["pinned"]=false; clients[0]=own;
    external["dpmsStatus"]=true; external["specialWorkspace"]=QJsonObject{{"id",1}}; monitors[1]=external;
    QVERIFY(verdict().isEmpty());
  }
  void compositorVerdicts() {
    auto clients=QJsonDocument::fromJson(R"([
      {"pid":123,"address":"ours","class":"omaroom","at":[100,100],"size":[800,600],"monitor":0,"workspace":{"id":1}},
      {"pid":456,"address":"peer","class":"Roam","title":"Call","at":[0,0],"size":[1000,800],"monitor":0,"workspace":{"id":1},"floating":true}
    ])").array();
    auto monitors=QJsonDocument::fromJson(R"([{"id":0,"activeWorkspace":{"id":1}}])").array();
    auto peer=clients[1].toObject();
    auto verdict=[&] { clients[1]=peer; return omaroom::visibilityVerdict(clients,monitors,peer,123).reason; };
    QCOMPARE(verdict(),QString("occluded-floating")); // Roam, fully containing us.
    peer["class"]="xdg-desktop-portal-hyprland"; QVERIFY(verdict().isEmpty());
    peer["class"]="Roam"; peer["size"]=QJsonArray{400,300}; QVERIFY(verdict().isEmpty());
    peer["size"]=QJsonArray{850,700}; QVERIFY(verdict().isEmpty()); // >90%, not full containment.
    peer["fullscreen"]=1; QCOMPARE(verdict(),QString("occluded-fullscreen"));
    peer["size"]=QJsonArray{700,600}; QVERIFY(verdict().isEmpty()); // Fullscreen flag alone is insufficient.
    peer["size"]=QJsonArray{1000,800};
    peer["workspace"]=QJsonObject{{"id",2}}; QVERIFY(verdict().isEmpty());
    monitors[0]=QJsonObject{{"id",0},{"activeWorkspace",QJsonObject{{"id",2}}}};
    QCOMPARE(verdict(),QString("workspace-hidden"));
    QVERIFY(omaroom::visibilityVerdict({}, {}, {},123).reason.isEmpty());
    omaroom::HiddenDebounce debounce;
    QVERIFY(!debounce.update("occluded-floating","peer",0));
    QVERIFY(!debounce.update("occluded-floating","peer",2999));
    QVERIFY(debounce.update("occluded-floating","peer",3000));
    QVERIFY(!debounce.update("","",3001)); // Immediate resume.
    for (int t=3100;t<9000;t+=100) {
      QVERIFY(!debounce.update("occluded-floating","peer",t));
      QVERIFY(!debounce.update("","",t+50));
    }
    QVERIFY(!debounce.update("occluded-fullscreen","peer",10000));
    QVERIFY(debounce.update("occluded-fullscreen","peer",13000));
    QVERIFY(!debounce.update("occluded-floating","new-peer",13001));
    QVERIFY(!debounce.update("minimized","",14000));
    QVERIFY(!debounce.update("minimized","",14999));
    QVERIFY(debounce.update("minimized","",15000));
    QVERIFY(!debounce.update("workspace-hidden","",16000));
    QVERIFY(debounce.update("workspace-hidden","",17000));
  }
  void meetingIdlePolicy() {
    for (int flags=0;flags<8;++flags) {
      QVERIFY(omaroom::idlePauseReason(true,true,flags&1,flags&2,flags&4,false).isEmpty());
      QCOMPARE(omaroom::idlePauseReason(true,true,flags&1,flags&2,flags&4,true),QString("locked"));
    }
    QCOMPARE(omaroom::idlePauseReason(false,true,true,false,false,false),QString("input-idle"));
    QCOMPARE(omaroom::idlePauseReason(false,true,false,true,false,false),QString("session-idle"));
    QVERIFY(omaroom::idlePauseReason(false,false,true,true,true,false).isEmpty());
  }
  void frameGapRecovery() {
    FrameHub hub;
    int logged=0; qint64 length=0;
    QSet<quint64> streams;
    hub.gapLogger=[&](zc::UserId id, zc::StreamKind kind, qint64 gap) {
      streams.insert(FrameHub::key(id,kind)); ++logged; length=gap;
    };
    uint8_t y[4]={}, u[1]={}, v[1]={};
    zc::Frame frame{}; frame.width=2; frame.height=2; frame.y=y; frame.u=u; frame.v=v;
    frame.y_stride=2; frame.uv_stride=1;
    QVERIFY(hub.push(2,zc::StreamKind::Share,frame));
    QVERIFY(hub.push(2,zc::StreamKind::Video,frame));
    hub.expect(0,zc::StreamKind::Preview); // Include a late first frame.
    QTest::qWait(1050);
    hub.push(2,zc::StreamKind::Share,frame);
    hub.push(2,zc::StreamKind::Video,frame);
    hub.push(0,zc::StreamKind::Preview,frame);
    QCOMPARE(logged,3); QCOMPARE(streams.size(),3); QVERIFY(length>1000);
    QTest::qWait(1050); hub.push(2,zc::StreamKind::Share,frame);
    QCOMPARE(logged,3); // Ten-second per-stream rate limit.
    hub.setEnabled(false); QTest::qWait(1050); hub.setEnabled(true);
    QVERIFY(hub.push(2,zc::StreamKind::Share,frame)); QCOMPARE(logged,3);
    hub.end(2,zc::StreamKind::Share); QVERIFY(hub.push(2,zc::StreamKind::Share,frame));
    QCOMPARE(logged,3);
  }
  void videoSuspension() {
    AppController controller(true);
    QObject self;
    controller.setVideoDemand(&self,0,{640,360});
    controller.setVideoDemand(&controller,2,{640,360});
    controller.join("123456789","","Suspend",false,false);
    QTRY_VERIFY(controller.inMeeting());
    VideoFrame frame;
    QTRY_VERIFY(controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    QTRY_VERIFY(controller.takeFrame(0,zc::StreamKind::Preview,0,&frame));
    QTRY_VERIFY(controller.takeFrame(2,zc::StreamKind::Share,0,&frame));
    QFile log(config_.path()+"/omaroom/logs/latest"); QVERIFY(log.open(QIODevice::ReadOnly));
    const auto created=log.readAll().count("createRenderer"); QVERIFY(created>0);
    controller.setVideoSuspended(true);
    controller.removeVideoDemand(&controller); // QML hides the entire layout.
    QVERIFY(!controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    QTest::qWait(350);
    QVERIFY(!controller.takeFrame(2,zc::StreamKind::Video,0,&frame));
    QVERIFY(controller.inMeeting());
    QVERIFY(!controller.participants().isEmpty());
    controller.on_audio_level(2,0.5F);
    QTRY_VERIFY(controller.audioLevels().value("2").toDouble()>0);
    QElapsedTimer resume; resume.start();
    controller.setVideoSuspended(false);
    controller.setVideoDemand(&controller,2,{640,360});
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(2,zc::StreamKind::Video,0,&frame),200);
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(0,zc::StreamKind::Preview,0,&frame),200);
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(2,zc::StreamKind::Share,0,&frame),200);
    QVERIFY(resume.elapsed()<200);
    qInfo("pause-test first delivered frame after resume=%lld ms",resume.elapsed());
    QTest::qWait(600); // Include deferred demand reconciliation.
    QVERIFY(log.seek(0)); QCOMPARE(log.readAll().count("createRenderer"),created);
  }
  void resetOnTerminal() {
    QFETCH(int, terminal);
    AppController controller(true);
    controller.setAutoAdmit(false);
    controller.setVideoDemand(&controller, 0, {640, 360});
    QObject remoteTile;
    controller.setVideoDemand(&remoteTile, 2, {640, 360});
    controller.join("123456789", "", "Remember me", false, false);
    QTRY_VERIFY(controller.inMeeting());
    controller.enableAiCompanion();
    QTRY_COMPARE(controller.aiCompanionStatus(), "On");
    controller.on_waiting_room({{99, "Waiting"}});
    controller.on_chat({2, "Ada", "Before leave", 1000, true});
    QTRY_COMPARE(controller.waitingRoom().size(), 1);
    QTRY_VERIFY(!controller.chatMessages().isEmpty());
    VideoFrame frame;
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
    QTRY_VERIFY(controller.takeFrame(2, zc::StreamKind::Video, 0, &frame));
    if (terminal == 0) controller.leave();
    else controller.on_state(terminal == 1 ? zc::MeetingState::Ended : zc::MeetingState::Failed, "test terminal");
    QTRY_VERIFY(!controller.inMeeting());
    // Late callbacks must not resurrect any meeting UI or subscriptions.
    controller.on_ai_companion(true, "smart_summary state=Started event=late call=none SDKError=none");
    controller.on_chat({2, "Ada", "Late message", 2000, true});
    controller.on_participants({{1, "Late self", true, true, false, false, true}});
    controller.on_waiting_room({{99, "Late guest"}});
    controller.on_active_speaker(2);
    controller.on_raw_recording_permission(true, true);
    QTest::qWait(100);
    QCOMPARE(controller.aiCompanionStatus(), "Off");
    QCOMPARE(controller.aiCompanionLabel(), "AI off");
    QVERIFY(controller.participants().isEmpty());
    QVERIFY(controller.waitingRoom().isEmpty());
    QVERIFY(controller.chatMessages().isEmpty());
    QCOMPARE(controller.activeSpeaker(), 0U);
    QVERIFY(!controller.localIsHost());
    QVERIFY(controller.micMuted());
    QVERIFY(!controller.videoOn());
    QVERIFY(!controller.sharing());
    QCOMPARE(controller.videoPermissionState(), "Unavailable");
    QVERIFY(!controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
    QVERIFY(!controller.takeFrame(2, zc::StreamKind::Video, 0, &frame));
    QVERIFY(!controller.takeFrame(3, zc::StreamKind::Share, 0, &frame));
    if (terminal != 0) {
      // Only the UI received the injected terminal status; resynchronize the
      // still-running fake before stopping it. Terminal leave is now a no-op.
      controller.on_state(zc::MeetingState::InMeeting, "resync fake for teardown");
      QTRY_VERIFY(controller.inMeeting());
    }
    controller.leave();
    QTRY_COMPARE(controller.meetingState(), "Meeting ended");
    controller.join("123456789", "", "Remember me", true, false);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
  }
  void audioTxNotifications() {
    AppController controller(true);
    // initialize_audio runs on the fake worker and queues an Idle callback.
    // Consume it before injecting InMeeting, or a delayed startup callback
    // can overwrite the test state and make later audio samples get ignored.
    QTRY_COMPARE(controller.stateDetail(), QString("SDK audio settings ready"));
    controller.on_state(zc::MeetingState::InMeeting, "test snapshot");
    QTRY_VERIFY(controller.inMeeting());
    QSignalSpy changed(&controller,&AppController::audioTxChanged);
    zc::AudioTxSample sample;
    sample.sdk_level=12; sample.sdk_muted=false; sample.join=zc::AudioJoin::Voip;
    sample.verdict=zc::AudioTxVerdict::Sending;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(changed.count(),1);
    QCOMPARE(controller.sdkSendLevel(),12);
    for (int i=0;i<25;++i) { sample.local_dbfs=-float(i); controller.on_audio_tx(sample); }
    QCoreApplication::processEvents();
    QCOMPARE(changed.count(),1); // Unbound local meter samples are not UI changes.
    sample.sdk_level=13; controller.on_audio_tx(sample);
    QTRY_COMPARE(changed.count(),2);
    QCOMPARE(controller.sdkSendLevel(),13);
    sample.verdict=zc::AudioTxVerdict::NotReaching; controller.on_audio_tx(sample);
    QTRY_COMPARE(changed.count(),3); QVERIFY(controller.audioTxWarning());
  }
  void roleAndSnapshot() {
    AppController controller(true);
    QTRY_VERIFY(controller.selfAudioLevel() > 0); // Initial device setup has completed.
    controller.on_state(zc::MeetingState::InMeeting, "test snapshot");
    controller.on_participants({{1, "Self", true, false, true}});
    controller.on_waiting_room({{8, "First"}, {9, "Second"}});
    QTRY_COMPARE(controller.waitingRoom().size(), 2);
    QVERIFY(controller.localIsHost()); // Includes co-hosts.
    controller.on_waiting_room({{9, "Renamed"}});
    QTRY_COMPARE(controller.waitingRoom().size(), 1);
    QCOMPARE(controller.waitingRoom()[0].toMap()["name"].toString(), "Renamed");
    controller.on_participants({{1, "Self", true, false, false}});
    controller.on_waiting_room({{9, "Hidden"}});
    QTRY_VERIFY(!controller.localIsHost());
    QCOMPARE(controller.waitingRoom().size(), 0);
  }
};
QTEST_MAIN(ControllerTest)
#include "controller_test.moc"
