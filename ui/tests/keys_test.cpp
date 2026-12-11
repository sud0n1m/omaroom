#include <QClipboard>
#include "appcontroller.h"
#include "theme.h"
#include "yuvvideoitem.h"
#include "windowactivity.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlComponent>
#include <QQmlProperty>
#include <QJSValue>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QFile>
#include <QImage>
#include <QtTest>
#include <map>
#include <QSignalSpy>
#include <QSettings>
#include <functional>
#include "productenv.h"

class KeysTest : public QObject {
  Q_OBJECT
  QTemporaryDir settings_;
 private slots:
  void initTestCase() {
    qputenv("XDG_CONFIG_HOME", settings_.path().toUtf8());
    qputenv("XDG_STATE_HOME", settings_.path().toUtf8());
    qmlRegisterType<I420VideoItem>("Omaroom", 1, 0, "I420Video");
    qmlRegisterSingletonType<Theme>("Omaroom", 1, 0, "Theme",
      [](QQmlEngine*, QJSEngine*) -> QObject* { return new Theme; });
  }
  void init() { QTest::failOnWarning(QRegularExpression(".*")); }
#ifdef OMAROOM_TEST_REAL_SDK
  void realBackendLaunch() {
    QTemporaryDir sdkHome;
    QVERIFY(sdkHome.isValid());
    // No real credentials or OAuth cache. The link-time auth stub rejects the
    // dummy JWT locally, after the actual SDK services have been created.
    const auto home = qgetenv("HOME");
    const auto id = qgetenv("ZC_CLIENT_ID");
    const auto secret = qgetenv("ZC_CLIENT_SECRET");
    qputenv("HOME", sdkHome.path().toUtf8());
    qputenv("ZC_CLIENT_ID", "offline-launch-test");
    qputenv("ZC_CLIENT_SECRET", "offline-launch-test");
    {
      AppController controller(false);
      QQmlApplicationEngine engine;
      load(engine, controller);
      QTRY_COMPARE(controller.meetingState(), "Unable to join");
      QVERIFY(!controller.inMeeting());
    } // SDK CleanUPSDK/AvatarMgr must also be warning-free.
    qputenv("HOME", home);
    if (id.isNull()) qunsetenv("ZC_CLIENT_ID"); else qputenv("ZC_CLIENT_ID", id);
    if (secret.isNull()) qunsetenv("ZC_CLIENT_SECRET"); else qputenv("ZC_CLIENT_SECRET", secret);
    QFile log(settings_.path() + "/omaroom/logs/latest");
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto contents = log.readAll();
    QVERIFY(contents.contains("InitSDK SDKError=0"));
    QVERIFY(contents.contains("CreateMeetingService SDKError=0"));
    QVERIFY(contents.contains("CreateSettingService SDKError=0"));
    QVERIFY(contents.contains("onAuthenticationReturn AuthResult="));
    QVERIFY(!contents.contains("[warning]"));
    for (const auto* asset : {"Avatar_Default", "people_avatar_big", "avatar_h323",
                              "avatar_phone", "avatar_phone_inmeeting_talking"}) {
      const QImage image(QStringLiteral(":/images/%1.png").arg(QString::fromLatin1(asset)));
      QVERIFY2(!image.isNull(), asset);
      QVERIFY(!image.scaledToWidth(80).isNull());
    }
  }
#endif
  void reconnectBannerAndOneKeyRetry() {
    qputenv("OMAROOM_FAKE_SCENARIO", "reconnect-fail");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Recovery", true, false);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    controller.on_meeting_notice("The host locked the meeting; new participants cannot join.");
    QTRY_VERIFY(findVisible(window->contentItem(), "meetingNotice"));
    QVERIFY(controller.inMeeting());
    QTRY_COMPARE(controller.meetingState(), QString("Reconnecting"));
    QVERIFY(findVisible(window->contentItem(), "recoveryBanner"));
    QVERIFY(!findVisible(window->contentItem(), "meetingStatePane"));
    const auto count = controller.participants().size();
    QVERIFY(count > 0);
    QTRY_VERIFY(controller.canRetry());
    QVERIFY(findVisible(window->contentItem(), "retryMeetingButton"));
    QTest::keyClick(window, Qt::Key_R);
    QTRY_VERIFY(controller.inMeeting());
    QCOMPARE(controller.participants().size(), count);
    QVERIFY(!window->property("showingEnded").toBool());
    controller.leave();
  }
  void resizeKeepsEveryRemoteStream() {
    qputenv("OMAROOM_PERF_SCENARIO","eleven");
    AppController controller(true);
    QSignalSpy frames(&controller,&AppController::frameReady);
    auto count=[&](uint id) {
      unsigned total=0;
      for (const auto& signal:frames) if (signal[0].toUInt()==id) ++total;
      return total;
    };
    auto logs=[&] {
      QFile file(settings_.path()+"/omaroom/logs/latest");
      if (!file.open(QIODevice::ReadOnly)) return QByteArray{};
      return file.readAll();
    };
    const auto logOffset=logs().size();
    auto currentLogs=[&] { return logs().mid(logOffset); };
    QQuickWindow window;
    window.resize(960,600);
    std::vector<std::unique_ptr<I420VideoItem>> tiles;
    for (uint id=2;id<=11;++id) {
      auto tile=std::make_unique<I420VideoItem>(window.contentItem());
      tile->setUserId(id); tile->setController(&controller);
      tiles.push_back(std::move(tile));
    }
    auto layout=[&] {
      for (size_t i=0;i<tiles.size();++i) {
        tiles[i]->setSize({window.width()/3.0,window.height()/4.0});
        tiles[i]->setPosition({double(i%3)*window.width()/3,double(i/3)*window.height()/4});
      }
    };
    connect(&window,&QWindow::widthChanged,&window,layout);
    connect(&window,&QWindow::heightChanged,&window,layout);
    layout(); window.show();
    controller.join("123456789","","Resize regression",true,true);
    QTRY_VERIFY(controller.inMeeting());
    qunsetenv("OMAROOM_PERF_SCENARIO");
    for (uint id=2;id<=11;++id) QTRY_VERIFY_WITH_TIMEOUT(count(id)>0,2000);
    const auto created=currentLogs().count("fake createRenderer");
    const auto demandUpdates=currentLogs().count("tile-device-pixels=");
    // Cross the 180 -> 360 class, then continue dragging within that class.
    // This lasts longer than the debounce and must not apply mid-drag.
    for (int i=0;i<12;++i) {
      window.resize(1950+i*3,1480+i*2);
      QTest::qWait(40);
      QCOMPARE(currentLogs().count("fake Raw WRONG_USAGE"),0);
      QCOMPARE(currentLogs().count("tile-device-pixels="),demandUpdates);
    }
    std::map<uint,unsigned> before;
    for (uint id=2;id<=11;++id) before[id]=count(id);
    QElapsedTimer deadline; deadline.start();
    QTest::qWait(150); // Still <250 ms since the final geometry change.
    QCOMPARE(currentLogs().count("fake Raw WRONG_USAGE"),0);
    QCOMPARE(currentLogs().count("tile-device-pixels="),demandUpdates);
    QTest::qWait(600);
    QCOMPARE(currentLogs().count("fake Raw WRONG_USAGE"),0);
    QVERIFY(currentLogs().contains("class=360p"));
    for (uint id=2;id<=11;++id) QVERIFY(count(id)>before[id]);
    QVERIFY(deadline.elapsed()<2000);
    QCOMPARE(currentLogs().count("fake createRenderer"),created);
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
  }
  void tileBorders() {
    AppController controller(true);
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("meetingController", &controller);
    QQuickWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QQmlComponent component(&engine, QUrl::fromLocalFile(
        QStringLiteral(OMAROOM_UI_SOURCE) + "/FrameTile.qml"));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    for (const QSizeF size : {QSizeF(220,124), QSizeF(367,206.4375), QSizeF(960,540)}) {
      for (bool compact : {false,true}) for (bool self : {false,true}) {
        for (int stream : {0,1}) {
          QVariantMap participant{{"id",2},{"name","Border"},{"self",self},
              {"talking",false},{"videoOn",true},{"muted",false},
              {"host",true},{"cohost",false},{"handRaised",true}};
          std::unique_ptr<QObject> object(component.createWithInitialProperties({
              {"participant",participant},{"compact",compact},{"streamKind",stream},
              {"permissionPlaceholder",false}}));
          auto* tile=qobject_cast<QQuickItem*>(object.get());
          QVERIFY(tile);
          tile->setParentItem(window.contentItem());
          tile->setSize(size);
          auto* video=tile->findChild<QQuickItem*>("tileVideo");
          auto* avatar=tile->findChild<QQuickItem*>("cameraOffPlaceholder");
          auto* permission=tile->findChild<QQuickItem*>("permissionPlaceholder");
          QVERIFY(video && avatar && permission);
          // Exercise both directions so bindings must follow live speaker changes.
          for (bool talking : {false,true,false}) {
            participant["talking"]=talking;
            tile->setProperty("participant",participant);
            const qreal border=talking ? (compact ? 2 : 3) : 1;
            QCOMPARE(QQmlProperty(tile,"border.width").read().toReal(),border);
            QCOMPARE(QQmlProperty(tile,"radius").read().toReal(),0.0);
            const QRectF inner=QRectF(QPointF(),size).adjusted(border,border,-border,-border);
            const QRectF picture(video->position(),video->size());
            // Shares reserve the speaking-border width so talking never resizes them.
            const qreal inset=stream==1 ? (compact ? 2 : 3) : border;
            const QRectF pictureArea=QRectF(QPointF(),size).adjusted(inset,inset,-inset,-inset);
            QCOMPARE(picture,pictureArea.adjusted(0,0,0,self && stream==1 ? -32 : 0));
            QVERIFY(inner.contains(picture));
            QCOMPARE(QRectF(avatar->position(),avatar->size()),inner);
            QCOMPARE(QRectF(permission->position(),permission->size()),inner);
            participant["videoOn"]=false;
            tile->setProperty("participant",participant);
            QCOMPARE(tile->size(),size);
            QCOMPARE(QRectF(avatar->position(),avatar->size()),inner);
            participant["videoOn"]=true;
            tile->setProperty("participant",participant);
            QTest::qWait(1); // Allow the badge RowLayout to polish.
            for (const auto* name : {"participantName","raisedHand","roleTag"}) {
              auto* badge=tile->findChild<QQuickItem*>(name);
              QVERIFY(badge);
              if (badge->isVisible())
                QVERIFY(inner.contains(badge->mapRectToItem(tile,badge->boundingRect())));
            }
          }
        }
      }
    }
  }
  void smallSelfGallery_data() {
    QTest::addColumn<int>("others"); QTest::addColumn<int>("width");
    for (int n:{0,1,2,3,5,12,25}) QTest::newRow(qPrintable(QString("others-%1").arg(n))) << n << 1440;
    QTest::newRow("narrow") << 5 << 600;
  }
  void smallSelfGallery() {
    QFETCH(int,others); QFETCH(int,width);
    AppController c(true); c.setGallerySelfView("small"); c.setSelfViewCollapsed(false); c.setAudioOnly(false);
    QQmlApplicationEngine engine; load(engine,c);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    window->resize(width,900); QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_VERIFY(c.selfAudioLevel()>0);
    std::vector<zc::Participant> people={{1,"Self",true,true}};
    for (int i=0;i<others;++i) people.push_back({unsigned(i+2),"Person "+std::to_string(i+1)});
    c.on_state(zc::MeetingState::InMeeting,"small self snapshot"); c.on_participants(people);
    auto* gallery=window->findChild<QQuickItem*>("participantGallery");
    auto* dock=window->findChild<QQuickItem*>("selfView"); QVERIFY(gallery && dock);
    QTRY_COMPARE(gallery->property("count").toInt(),std::max(1,others));
    QTRY_COMPARE(dock->isVisible(),others>0);
    for (bool pane:{false,true}) {
      window->setProperty("rightPanelOpen",pane);
      QTest::qWait(100);
      const QRectF dockRect=dock->mapRectToItem(gallery,dock->boundingRect());
      int visible=0;
      QList<QRectF> boxes;
      for (auto* tile:gallery->childItems()) {
        if ((tile->objectName()!="selfTile" && tile->objectName()!="participantTile") || !tile->isVisible()) continue;
        ++visible;
        QCOMPARE(tile->objectName()=="selfTile",others==0);
        QRectF r(tile->position(),tile->size());
        QVERIFY(r.width()>0); QVERIFY(qAbs(r.width()/r.height()-16.0/9)<0.001);
        QVERIFY(QRectF(0,0,gallery->property("availableWidth").toReal(),gallery->height()).adjusted(-0.01,-0.01,0.01,0.01).contains(r));
        if (others>=2) QVERIFY(!r.intersects(dockRect.adjusted(-7.99,-7.99,7.99,7.99)));
        if (others==1) QCOMPARE(r.width(),std::min(gallery->property("availableWidth").toReal(),gallery->height()*16/9));
        for (const auto& box:boxes) QVERIFY(!r.intersects(box));
        boxes.append(r);
      }
      QCOMPARE(visible,std::max(1,others));
      const auto selected=gallery->property("fit").value<QJSValue>();
      if (others==1) {
        QVERIFY(qAbs(dockRect.right()-(gallery->property("availableWidth").toReal()-18))<0.001);
        QVERIFY(qAbs(dockRect.bottom()-(gallery->height()-18))<0.001);
      }
      if (others>=2 && selected.property("kind").toString()=="slot") {
        const auto v=selected.property("slot");
        const QRectF slotRect(v.property("x").toNumber(),v.property("y").toNumber(),
                              v.property("width").toNumber(),v.property("height").toNumber());
        QVERIFY(slotRect.adjusted(-0.001,-0.001,0.001,0.001).contains(dockRect));
        QVERIFY(qAbs(dockRect.right()-slotRect.right())<0.001);
        QVERIFY(qAbs(dockRect.bottom()-slotRect.bottom())<0.001);
        QVERIFY(qAbs(dockRect.width()/dockRect.height()-16.0/9)<0.001);
        const double gridRight=(gallery->property("availableWidth").toReal()+
          selected.property("columns").toInt()*selected.property("width").toNumber()+
          (selected.property("columns").toInt()-1)*gallery->property("spacing").toReal())/2;
        QVERIFY(qAbs(dockRect.right()-gridRight)<0.001);
        if (selected.property("rows").toInt()>1) {
          double remoteRight=0; for (const auto& r:boxes) remoteRight=std::max(remoteRight,r.right());
          QVERIFY(qAbs(dockRect.right()-remoteRight)<0.001);
        }
      }
      QString tag=others?QString::number(others)+"-others":"alone";
      if (width==600) tag="narrow";
      if (pane) tag+="-pane";
      shot(window,qPrintable("self-small-"+tag));
    }
    if (others==2 && width==1440) {
      window->setProperty("rightPanelOpen",false);
      window->contentItem()->forceActiveFocus();
      QTest::keyClick(window,Qt::Key_Y); QTRY_VERIFY(c.selfViewCollapsed());
      QTRY_VERIFY(findVisible(window->contentItem(),"selfViewChip"));
      const auto chipFit=gallery->property("fit").value<QJSValue>();
      QCOMPARE(chipFit.property("kind").toString(),"overlay");
      QCOMPARE(chipFit.property("width").toNumber(),(gallery->width()-8)/2);
      shot(window,"self-small-collapsed");
      { AppController restored(true); QVERIFY(restored.selfViewCollapsed()); }
      QTest::keyClick(window,Qt::Key_Y); QTRY_VERIFY(!c.selfViewCollapsed());
      c.on_active_speaker(3); QTRY_COMPARE(c.speakerStageUser(),3U);
      c.on_active_speaker(1); QTRY_COMPARE(c.activeSpeaker(),1U);
      window->setProperty("galleryView",false);
      auto* speaker=window->findChild<QQuickItem*>("speakerStage");
      QTRY_VERIFY(speaker->isVisible());
      QTRY_COMPARE(speaker->property("participant").toMap().value("id").toUInt(),3U);
      QVERIFY(dock->isVisible()); shot(window,"self-small-speaker-self-talking");
      window->setProperty("galleryView",true);
      c.setGallerySelfView("equal");
      QTRY_COMPARE(gallery->property("count").toInt(),3);
      QTRY_VERIFY(!dock->isVisible()); shot(window,"self-small-equal-tile");
      // Exercise the actual inline settings actions, not only the setter.
      QTest::keyClick(window,Qt::Key_Comma);
      auto* small=findVisible(window->contentItem(),"gallerySelf_small");
      auto* equal=findVisible(window->contentItem(),"gallerySelf_equal"); QVERIFY(small && equal);
      QVERIFY(QMetaObject::invokeMethod(small,"clicked")); QTRY_COMPARE(c.gallerySelfView(),"small");
      QVERIFY(QMetaObject::invokeMethod(equal,"clicked")); QTRY_COMPARE(c.gallerySelfView(),"equal");
      c.setGallerySelfView("small");
    }
    QCOMPARE(QGuiApplication::topLevelWindows().size(),1);
  }
  void fittedGallery_data() {
    QTest::addColumn<QByteArray>("scenario");
    QTest::addColumn<int>("count");
    QTest::newRow("eleven") << QByteArray("eleven") << 11;
    QTest::newRow("twentyfive") << QByteArray("twentyfive") << 25;
  }
  void fittedGallery() {
    QFETCH(QByteArray, scenario); QFETCH(int, count);
    qputenv("OMAROOM_PERF_SCENARIO",scenario);
    AppController controller(true);
    controller.setGallerySelfView("equal");
    QSignalSpy frames(&controller,&AppController::frameReady);
    QQmlApplicationEngine engine;
    load(engine,controller);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    window->resize(1517,830);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789","","Gallery",true,false);
    QTRY_COMPARE(controller.participants().size(),count);
    window->setProperty("galleryView",true);
    auto* gallery=findVisible(window->contentItem(),"participantGallery");
    QVERIFY(gallery);
    for (bool panel:{false,true}) {
      window->setProperty("rightPanelTab",1);
      window->setProperty("rightPanelOpen",panel);
      QTest::qWait(400);
      QList<QRectF> bounds;
      for (auto* tile:gallery->childItems()) {
        if (tile->objectName()!="selfTile" && tile->objectName()!="participantTile") continue;
        const QRectF rect(tile->position(),tile->size());
        QVERIFY(QRectF(0,0,gallery->width(),gallery->height()).adjusted(-0.01,-0.01,0.01,0.01).contains(rect));
        QVERIFY(qAbs(tile->width()/tile->height()-16.0/9)<0.001);
        for (const auto& other:bounds) QVERIFY(!rect.intersects(other));
        bounds.append(rect);
        auto* name=findVisible(tile,"participantName");
        QVERIFY(name);
        QVERIFY(QRectF(0,0,tile->width(),tile->height()).contains(name->mapRectToItem(tile,QRectF(0,0,name->width(),name->height()))));
      }
      QCOMPARE(bounds.size(),count);
      if (count==11) QCOMPARE(gallery->property("columns").toInt(),panel?3:4);
    }
    for (int id=2;id<=count;++id) {
      auto received=[&] {
        for (const auto& frame:frames) if (frame[0].toUInt()==unsigned(id)) return true;
        return false;
      };
      QTRY_VERIFY_WITH_TIMEOUT(received(),2000);
    }
    // A camera-off participant keeps exactly the same tile and avatar geometry.
    controller.toggleVideo();
    QTRY_VERIFY(findVisible(gallery,"cameraOffPlaceholder"));
    controller.leave();
    controller.setGallerySelfView("small");
    qunsetenv("OMAROOM_PERF_SCENARIO");
  }
  void adaptiveWidths() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.signIn();
    QTRY_COMPARE(controller.upcomingMeetings().size(), 5);
    auto* prejoin = window->findChild<QQuickItem*>("prejoinPane");
    auto* start = window->findChild<QQuickItem*>("startMeetingPanel");
    auto* join = window->findChild<QQuickItem*>("joinCard");
    window->resize(600, 650);
    QTRY_VERIFY(prejoin->property("stacked").toBool());
    QTRY_VERIFY(start->y() >= join->y() + join->height());
    QTRY_VERIFY(prejoin->property("contentHeight").toReal() > prejoin->height());
    QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
    QTRY_COMPARE(controller.upcomingMeetings().size(), 12);
    QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
    QTRY_COMPARE(controller.upcomingMeetings().size(), 5);
    controller.join("123456789", "", "Responsive host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    auto* bar = window->findChild<QQuickItem*>("bottomBar");
    for (const int width : {1500, 900, 600, 420, 360}) {
      window->resize(width, 650);
      QTest::qWait(30);
      for (const auto* name : {"muteButton", "videoButton", "shareButton", "leaveControl"}) {
        auto* item = findVisible(window->contentItem(), name);
        QVERIFY(item);
        const auto bounds = item->mapRectToScene(item->boundingRect());
        QVERIFY2(bounds.left() >= 0 && bounds.right() <= width, name);
        QVERIFY(item->width() >= item->implicitWidth());
      }
      auto* leave = findVisible(window->contentItem(), "leaveControl");
      QVERIFY(qAbs(leave->mapRectToScene(leave->boundingRect()).right() - (width - 8)) < 1);
      auto* meter = findVisible(window->contentItem(), "selfMicMeter");
      auto* state = findVisible(window->contentItem(), "stateStatus");
      QVERIFY(meter && state);
      QVERIFY(state->mapToScene(QPointF()).x() >= meter->mapToScene(QPointF(meter->width(), 0)).x());
      const int mode = bar->property("presentation").toInt();
      if (width == 1500) QCOMPARE(mode, 0);
      if (width == 900) QVERIFY(mode <= 1);
      if (width == 600) QVERIFY(mode >= 2);
    }
    for (int width = 360; width <= 1200; width += 7) {
      window->resize(width, 650);
      QTest::qWait(1);
      qreal previousRight = 0;
      for (const auto* name : {"muteButton", "videoButton", "shareButton", "peopleButton", "chatButton", "aiStatusButton", "handButton", "audioButton", "moreButton", "leaveControl"}) {
        auto* item = findVisible(window->contentItem(), name);
        if (!item) continue;
        const auto bounds = item->mapRectToScene(item->boundingRect());
        QVERIFY2(bounds.left() >= previousRight && bounds.right() <= width, name);
        QVERIFY(item->width() >= item->implicitWidth());
        previousRight = bounds.right();
      }
    }
    window->resize(600, 650);
    QTRY_VERIFY(bar->property("presentation").toInt() >= 2);
    QTest::qWait(50); // Finish the final resize/layout frame before keyboard input.
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Period);
    QTRY_VERIFY(bar->property("moreOpen").toBool());
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
    controller.on_chat({2, "Ada", "Unread in More", 2000, true});
    QTRY_COMPARE(controller.chatUnread(), 1);
    QTRY_VERIFY(findVisible(window->contentItem(), "more_chatButton")->property("text").toString().contains("(1)"));
    QTest::keyClick(window, Qt::Key_H);
    QTRY_VERIFY(findVisible(window->contentItem(), "more_handButton")->property("text").toString().contains("Lower hand"));
    QTest::keyClick(window, Qt::Key_A);
    QTRY_VERIFY(findVisible(window->contentItem(), "more_aiStatusButton")->property("text").toString().contains("Summary running"));
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!bar->property("moreOpen").toBool());
    QVERIFY(!window->property("leaveConfirm").toBool());
    QTest::keyClick(window, Qt::Key_P);
    QTRY_VERIFY(window->property("rightPanelOpen").toBool());
    QVERIFY(window->property("panelOverStage").toBool());
    QCOMPARE(window->findChild<QQuickItem*>("stage")->width(), 600.0);
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::keyClick(window, Qt::Key_M);
    QTRY_VERIFY(!controller.micMuted());
  }
  void selfViewDocksWhenOwnTileIsOffStage() {
    qputenv("OMAROOM_PERF_SCENARIO", "gallery"); // no share, so no filmstrip
    AppController controller(true);
    controller.setGallerySelfView("equal");
    controller.setSelfViewCollapsed(false);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Mirror", true, false);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(controller.videoOn());
    // Gallery already shows the local tile.
    QTest::qWait(100);
    QVERIFY(!findVisible(window->contentItem(), "selfView"));
    window->setProperty("galleryView", false);
    controller.on_active_speaker(2);
    QTRY_VERIFY(findVisible(window->contentItem(), "selfView"));
    QVERIFY(findVisible(window->contentItem(), "selfViewPanel"));
    QTRY_COMPARE_WITH_TIMEOUT(controller.selfVideoState(), QString("Live"), 4000);
    QVERIFY(controller.selfVideoFps() >= 10);
    QVERIFY(controller.selfVideoSize().height() > 0);
    window->resize(1280, 760);
    shot(window, "self-view-live");
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Y);
    QTRY_VERIFY(findVisible(window->contentItem(), "selfViewChip"));
    shot(window, "self-view-hidden");
    QVERIFY(!findVisible(window->contentItem(), "selfViewPanel"));
    // The chip thumbnail keeps the self stream subscribed, so the rate stays live.
    QTest::qWait(2200);
    QCOMPARE(controller.selfVideoState(), QString("Live"));
    QTest::keyClick(window, Qt::Key_Y);
    QTRY_VERIFY(findVisible(window->contentItem(), "selfViewPanel"));
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
    // Self speech retains the last other speaker, even after fake speaker rotation.
    controller.on_active_speaker(2);
    QTRY_COMPARE(controller.speakerStageUser(), 2U);
    controller.on_active_speaker(1);
    QTRY_COMPARE(controller.activeSpeaker(), 1U);
    QTRY_VERIFY(findVisible(window->contentItem(), "selfView"));
    QCOMPARE(controller.speakerStageUser(), 2U);
    controller.on_active_speaker(2);
    QTRY_VERIFY(findVisible(window->contentItem(), "selfView"));
    QTest::keyClick(window, Qt::Key_V);
    QTRY_VERIFY(!controller.videoOn());
    QTRY_COMPARE(controller.selfVideoState(), QString("Off"));
    auto* action = findVisible(window->contentItem(), "selfViewAction");
    QVERIFY(action);
    QCOMPARE(action->property("text").toString(), QString("Start video  V"));
    shot(window, "self-view-camera-off");
    qunsetenv("OMAROOM_PERF_SCENARIO");
  }
  void sharingFilmstripGeometry_data() {
    QTest::addColumn<QString>("position");
    QTest::addColumn<int>("width");
    QTest::newRow("top-wide") << QString("top") << 1440;
    QTest::newRow("bottom-wide") << QString("bottom") << 1440;
    QTest::newRow("top-overlay-pane") << QString("top") << 600;
    QTest::newRow("bottom-overlay-pane") << QString("bottom") << 600;
  }
  void sharingFilmstripGeometry() {
    QFETCH(QString, position);
    QFETCH(int, width);
    AppController controller(true);
    controller.setShareFilmstripPosition(position);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->resize(width, 900);
    QTRY_VERIFY(controller.selfAudioLevel() > 0); // Initial fake setup finished.
    // Event snapshot, avoiding periodic fake-meeting changes to banners/shares.
    controller.on_state(zc::MeetingState::InMeeting, "filmstrip geometry");
    controller.on_participants({{1, "Self", true, true},
                                {2, "Ada", false, false, false, false, true, true}});
    QTRY_VERIFY(window->property("fullShareStage").toBool());
    auto* stage = window->findChild<QQuickItem*>("stage");
    auto* layout = window->findChild<QQuickItem*>("fullShareLayout");
    auto* strip = window->findChild<QQuickItem*>("shareFilmstrip");
    auto* share = window->findChild<QQuickItem*>("shareStage");
    auto* self = window->findChild<QQuickItem*>("selfView");
    QVERIFY(stage && layout && strip && share && self);
    const bool top = position == "top";
    QTRY_COMPARE(strip->y(), top ? 0.0 : layout->height() - strip->height());
    QTRY_COMPARE(share->y(), top ? strip->height() + 12 : 0.0);
    QTRY_COMPARE(share->height(), layout->height() - strip->height() - 12);
    QTRY_COMPARE(QQmlProperty(self, "anchors.bottomMargin").read().toReal(),
                 top ? 30.0 : 18.0 + strip->height() + 12 + 12);
    QTRY_VERIFY(share->property("item").value<QObject*>());
    auto* name = share->property("item").value<QObject*>()->findChild<QQuickItem*>("participantName");
    QVERIFY(name);
    const auto nameBounds = name->mapRectToItem(layout, name->boundingRect());
    QVERIFY(nameBounds.top() >= share->y());
    QVERIFY(nameBounds.bottom() <= share->y() + share->height());
    shot(window, qPrintable(QString("share-filmstrip-%1-%2").arg(position, width == 600 ? "narrow" : "wide")));
    // Scroll the local tile off stage and verify the docked view itself, not
    // just its anchor value. This uses event snapshots, without live devices.
    controller.on_participants({{1, "Self", true, true},
      {2, "Ada", false, false, false, false, true, true},
      {3, "Grace"}, {4, "Linus"}, {5, "Margaret"}, {6, "Alan"}, {7, "Barbara"}, {8, "Ken"}});
    QTRY_VERIFY(strip->property("contentWidth").toReal() > strip->width());
    strip->setProperty("contentX", strip->property("contentWidth").toReal() - strip->width());
    QTRY_VERIFY(!window->property("selfTileOnStage").toBool());
    QTRY_VERIFY(self->isVisible());
    QTRY_COMPARE(self->y() + self->height(), stage->height() - (top ? 30.0 : 18.0 + strip->height() + 24));
    window->setProperty("rightPanelOpen", true);
    QTRY_COMPARE(window->property("panelOverStage").toBool(), width == 600);
    QTRY_COMPARE(stage->width(), width == 600 ? 600.0 : 1060.0);
    QTRY_COMPARE(self->x() + self->width(), stage->width() - (width == 600 ? 410.0 : 30.0));
    QTRY_VERIFY(self->x() >= 30.0);
    shot(window, qPrintable(QString("share-filmstrip-%1-%2-pane").arg(position, width == 600 ? "narrow" : "wide")));
    // Both strip positions must respect banners above the shared content.
    controller.on_waiting_room({{90, "Waiting guest"}});
    auto* waiting = window->findChild<QQuickItem*>("waitingStrip");
    QTRY_VERIFY(waiting->isVisible());
    QTRY_COMPARE(layout->y(), waiting->y() + waiting->height() + 12);
    zc::AudioTxSample tx;
    tx.sdk_muted = tx.mute_intent = false; tx.join = zc::AudioJoin::Voip;
    tx.verdict = zc::AudioTxVerdict::NotReaching;
    controller.on_audio_tx(tx);
    auto* warning = window->findChild<QQuickItem*>("audioTxBanner");
    QTRY_VERIFY(warning->isVisible());
    QTRY_COMPARE(layout->y(), warning->y() + warning->height() + 12);
    QVERIFY(warning->y() >= waiting->y() + waiting->height());
    // Wide panes reserve space; narrow panes overlay and preserve horizontal
    // filmstrip visibility math. Neither changes the vertical strip placement.
    window->setProperty("rightPanelOpen", true);
    QTRY_COMPARE(window->property("panelOverStage").toBool(), width == 600);
    QTRY_COMPARE(stage->width(), width == 600 ? 600.0 : 1060.0);
    QTRY_COMPARE(strip->width(), stage->width() - 36);
    QTRY_COMPARE(share->width(), strip->width());
    QTRY_COMPARE(strip->y(), top ? 0.0 : layout->height() - strip->height());
    QTRY_COMPARE(share->height(), layout->height() - strip->height() - 12);
    shot(window, qPrintable(QString("share-filmstrip-%1-%2-banners").arg(position, width == 600 ? "narrow" : "wide")));
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
    controller.setShareFilmstripPosition("top");
  }
  void sharingFilmstripShortcutAndSettings() {
    AppController controller(true);
    controller.setShareFilmstripPosition("top");
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_F); // No meeting/share stage yet.
    QCOMPARE(controller.shareFilmstripPosition(), "top");
    QTRY_VERIFY(controller.selfAudioLevel() > 0); // Initial fake setup finished.
    controller.on_state(zc::MeetingState::InMeeting, "filmstrip shortcut");
    controller.on_participants({{1, "Self", true, true},
                                {2, "Ada", false, false, false, false, true, true}});
    QTRY_VERIFY(window->property("fullShareStage").toBool());
    window->contentItem()->forceActiveFocus();
    const bool selfOnStage = window->property("selfTileOnStage").toBool();
    QTest::keyClick(window, Qt::Key_F);
    QTRY_COMPARE(controller.shareFilmstripPosition(), "bottom");
    QCOMPARE(window->property("selfTileOnStage").toBool(), selfOnStage);
    {
      AppController reloaded(true);
      QCOMPARE(reloaded.shareFilmstripPosition(), "bottom");
    }
    QTest::keyClick(window, Qt::Key_F);
    QTRY_COMPARE(controller.shareFilmstripPosition(), "top");
    controller.toggleShare();
    QTRY_VERIFY(controller.shareSheetOpen());
    shot(window, "share-filmstrip-share-sheet");
    QTest::keyClick(window, Qt::Key_F);
    QCOMPARE(controller.shareFilmstripPosition(), "top");
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!controller.shareSheetOpen());
    QVERIFY(!window->property("leaveConfirm").toBool());
    window->contentItem()->forceActiveFocus();
    window->setProperty("leaveConfirm", true);
    QTest::keyClick(window, Qt::Key_F);
    QCOMPARE(controller.shareFilmstripPosition(), "top");
    window->setProperty("leaveConfirm", false);
    controller.setAudioOnly(true);
    QTRY_VERIFY(!window->property("fullShareStage").toBool());
    QTest::keyClick(window, Qt::Key_F);
    QCOMPARE(controller.shareFilmstripPosition(), "top");
    controller.setAudioOnly(false);
    QTest::keyClick(window, Qt::Key_Comma);
    auto* bottom = findVisible(window->contentItem(), "shareFilmstrip_bottom");
    auto* top = findVisible(window->contentItem(), "shareFilmstrip_top");
    QVERIFY(bottom && top);
    QVERIFY(QMetaObject::invokeMethod(bottom, "clicked"));
    QTRY_COMPARE(controller.shareFilmstripPosition(), "bottom");
    QVERIFY(QMetaObject::invokeMethod(top, "clicked"));
    QTRY_COMPARE(controller.shareFilmstripPosition(), "top");
    // A focused chat input consumes F as text, without toggling the strip.
    window->setProperty("rightPanelTab", 1);
    QTRY_VERIFY(window->property("textInputFocused").toBool());
    QTest::keyClick(window, Qt::Key_F);
    QCOMPARE(controller.shareFilmstripPosition(), "top");
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
  }
  void selfShareModes() {
    AppController controller(true);
    controller.setSelfSharePreview("thumbnail");
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Share host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    // Fake begins with Ada sharing: remote still fills the stage.
    QTRY_COMPARE(controller.shareUser(), 2U);
    QTRY_VERIFY(findVisible(window->contentItem(), "shareStage"));
    QVERIFY(!findVisible(window->contentItem(), "sharingBanner"));
    window->setProperty("galleryView", false);
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_S);
    QTRY_VERIFY(controller.shareSheetOpen());
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(controller.selfSharing());
    QTRY_COMPARE(controller.shareUser(), 0U);
    QTRY_VERIFY(findVisible(window->contentItem(), "participantGallery"));
    QTRY_VERIFY(findVisible(window->contentItem(), "selfShareThumbnail"));
    auto* banner = findVisible(window->contentItem(), "sharingBanner");
    QVERIFY(banner);
    QCOMPARE(banner->property("text").toString(), QString::fromUtf8("■ SHARING  Screen or window · voice only"));
    auto* thumbnail = findVisible(window->contentItem(), "selfShareThumbnail");
    QTRY_VERIFY(thumbnail->property("item").value<QObject*>());
    auto* tile = thumbnail->property("item").value<QObject*>();
    QCOMPARE(tile->findChild<QObject*>("participantName")->property("text").toString(), "Your screen");
    QCOMPARE(tile->findChild<QObject*>("tileVideo")->property("userId").toUInt(), controller.selfUser());
    QVERIFY(!tile->findChild<QQuickItem*>("roleTag")->isVisible());
    auto* remoteTile = findVisible(window->contentItem(), "participantTile");
    QVERIFY(remoteTile);
    QVERIFY(!remoteTile->findChild<QQuickItem*>("roleTag")->isVisible());
    QVERIFY(!findVisible(window->contentItem(), "shareStage"));
    // Exercise actual inline settings actions, with no popup/toplevel.
    QTest::keyClick(window, Qt::Key_Comma);
    auto* full = findVisible(window->contentItem(), "sharePreview_full");
    QVERIFY(full);
    QVERIFY(QMetaObject::invokeMethod(full, "clicked"));
    QTRY_COMPARE(controller.selfSharePreview(), "full");
    QTRY_VERIFY(findVisible(window->contentItem(), "shareStage"));
    controller.setShareFilmstripPosition("top");
    shot(window, "share-filmstrip-self-full-top");
    controller.setShareFilmstripPosition("bottom");
    shot(window, "share-filmstrip-self-full-bottom");
    controller.setShareFilmstripPosition("top");
    QVERIFY(!findVisible(window->contentItem(), "participantGallery"));
    QVERIFY(!thumbnail->property("item").value<QObject*>());
    auto* none = findVisible(window->contentItem(), "sharePreview_none");
    QVERIFY(none);
    QVERIFY(QMetaObject::invokeMethod(none, "clicked"));
    QTRY_COMPARE(controller.selfSharePreview(), "none");
    QTRY_VERIFY(findVisible(window->contentItem(), "participantGallery"));
    QVERIFY(!findVisible(window->contentItem(), "shareStage"));
    QVERIFY(findVisible(window->contentItem(), "sharingBanner"));
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
    // S reopens the sheet; Stop is a separate action and releases frames.
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_S);
    QTRY_VERIFY(controller.shareSheetOpen());
    controller.cancelShare(); controller.closeShareSheet();
    QTRY_VERIFY(!controller.selfSharing());
    QVERIFY(!findVisible(window->contentItem(), "sharingBanner"));
    VideoFrame frame;
    QVERIFY(!controller.takeFrame(controller.selfUser(), zc::StreamKind::Share, 0, &frame));
    // A host/SDK stop callback must win even when the last self snapshot
    // still says sharing. No UI command/optimistic flag is involved.
    controller.on_participants({{1, "Self", true, true, false, true, false, true}});
    controller.on_share_state(zc::ShareState::Sending, "");
    controller.setSelfSharePreview("full");
    QTRY_VERIFY(findVisible(window->contentItem(), "sharingBanner"));
    controller.on_share_state(zc::ShareState::Idle, "Stopped by host");
    QTRY_VERIFY(!findVisible(window->contentItem(), "sharingBanner"));
    QVERIFY(!findVisible(window->contentItem(), "shareStage"));
    controller.on_share_state(zc::ShareState::PickerOpen, "Choosing a screen");
    QTRY_VERIFY(controller.sharePickerOpen());
    QVERIFY(!findVisible(window->contentItem(), "sharingBanner"));
    controller.setSelfSharePreview("thumbnail");
  }
  void shareKeysAndPickerCancel() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Share host", false, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_S);
    QTRY_VERIFY(controller.shareSheetOpen());
    QVERIFY(!controller.sharing());
    QTRY_COMPARE(controller.shareAudioApps().size(), 3);
    controller.chooseSharePicture(false);
    QVERIFY(!controller.shareCanStart());
    QTRY_VERIFY(findVisible(window->contentItem(), "shareSound_Spotify"));
    auto* spotify=findVisible(window->contentItem(), "shareSound_Spotify");
    spotify->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(controller.shareSummary().contains("Spotify"));
    QVERIFY(controller.shareCanStart());
    for (int i=0;i<10;++i) {
      QTest::keyClick(window,Qt::Key_Tab);
      auto sheetHasFocus=[&] {
        auto* focus=window->activeFocusItem();
        while (focus && focus->objectName()!="shareSheet") focus=focus->parentItem();
        return focus!=nullptr;
      };
      QTRY_VERIFY(sheetHasFocus()); // Tab remains inside the sheet.
    }
    shot(window, "share-audio-before");
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!controller.shareSheetOpen());
    QVERIFY(!controller.sharing());
    QVERIFY(!window->property("leaveConfirm").toBool());
    QTest::keyClick(window, Qt::Key_S);
    QTRY_VERIFY(controller.shareSheetOpen());
    // Return on a focused sound row starts the share and leaves the row as
    // it was, whatever the platform theme (gtk3 makes Return press buttons;
    // see ui-keys-gtk3).
    auto* slack=findVisible(window->contentItem(), "shareSound_Slack");
    QVERIFY(slack);
    slack->forceActiveFocus();
    QVERIFY(!slack->property("checked").toBool());
    QTest::keyClick(window, Qt::Key_Return);
    QVERIFY(!slack->property("checked").toBool());
    QVERIFY(!controller.shareSummary().contains("Slack"));
    QVERIFY(!controller.sharing()); // music uses the mic channel, without a Zoom share
    QVERIFY(!controller.selfSharing());
    QTRY_VERIFY(!controller.shareSheetOpen());
    QTRY_VERIFY(controller.shareSoundReady());
    QTRY_VERIFY(controller.shareSoundLeft()>0);
    QVERIFY(controller.shareSoundThroughMic());
    QTest::keyClick(window, Qt::Key_S);
    QTRY_VERIFY(controller.shareSheetOpen());
    auto* chromium=findVisible(window->contentItem(), "shareSound_Chromium");
    QVERIFY(chromium);
    chromium->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(controller.shareSummary().contains("Spotify + Chromium"));
    QTest::qWait(250); // meter updates preserve focus and delegates
    QVERIFY(chromium->hasActiveFocus());
    QTest::keyClick(window,Qt::Key_M);
    QTRY_VERIFY(controller.micMuted());
    QTRY_VERIFY(!controller.shareSoundReady());
    QTest::keyClick(window,Qt::Key_M);
    QTRY_VERIFY(controller.shareSoundReady());
    shot(window, "share-audio-live");
    controller.chooseSharePicture(true);
    QTRY_VERIFY(controller.selfSharing());
    shot(window, "share-audio-picture-live");
    window->resize(500, 650);
    QTest::qWait(100);
    shot(window, "share-audio-compact");
    window->resize(1440,900);
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!controller.shareSheetOpen());
    QVERIFY(controller.sharing());
    QVERIFY(!window->property("leaveConfirm").toBool());
    controller.toggleShareSound("spotify:Spotify"); controller.toggleShareSound("chromium:Chromium");
    QTRY_VERIFY(controller.shareSoundLeft()==0);
    QVERIFY(controller.sharing()); // unticking every app preserves share
    controller.on_share_audio_state({{"gone"},true,true,0,0,0,12,{}});
    QTRY_VERIFY(controller.shareSoundNote().contains("Waiting"));
    controller.on_share_state(zc::ShareState::Idle, "Sharing stopped by host or meeting");
    QTRY_VERIFY(!controller.sharing());
    QVERIFY(controller.shareNote().contains("host"));
    controller.cancelShare();
    QTRY_VERIFY(!controller.sharing());
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
  }
  void micMixFailureIsRed() {
    qputenv("OMAROOM_FAKE_SCENARIO","share-audio-failure");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine; load(engine,controller);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789","","Sound failure",false,true);
    QTRY_VERIFY(controller.inMeeting());
    controller.toggleShare(); controller.chooseSharePicture(false);
    QTRY_COMPARE(controller.shareAudioApps().size(),3);
    controller.toggleShareSound("spotify:Spotify");
    QTRY_VERIFY(controller.shareSoundError());
    QVERIFY(!controller.shareSoundReady()); QVERIFY(!controller.sharing());
    QVERIFY(controller.shareSoundNote().contains("Sound isn't reaching the meeting (SDKError=3)"));
    auto* chip=findVisible(window->contentItem(),"sharingBanner"); QVERIFY(chip);
    QVERIFY(chip->property("text").toString().contains("SOUND ERROR"));
    QCOMPARE(chip->property("soundColor").value<QColor>(),engine.singletonInstance<Theme*>("Omaroom","Theme")->red());
    shot(window,"share-audio-failure");
    controller.closeShareSheet();
    QTRY_VERIFY(controller.shareSoundError());
    QCOMPARE(QGuiApplication::topLevelWindows().size(),1);
  }
  void emptyInitialMeetingAndDebounce() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto* field = window->findChild<QQuickItem*>("meetingNumber");
    QVERIFY(field);
    QCOMPARE(field->property("text").toString(), "");
    QCOMPARE(field->property("placeholderText").toString(), "Meeting ID or Zoom link");
    controller.signIn();
    QTRY_COMPARE(controller.authState(), "Signed in");
    QTest::qWait(700);
    QVERIFY(controller.meetingOwnership().isEmpty());
    field->forceActiveFocus();
    for (const char digit : std::string("123456789")) QTest::keyClick(window, static_cast<Qt::Key>(digit));
    QTest::qWait(300);
    QVERIFY(!controller.ownershipChecking());
    QVERIFY(controller.meetingOwnership().isEmpty());
    QTRY_COMPARE(controller.meetingOwnership(), "You host this meeting");
  }
  void joinKeys_data() {
    QTest::addColumn<QString>("field");
    QTest::addColumn<int>("key");
    for (const auto* field : {"meetingNumber", "passcode", "displayName", "joinButton"}) {
      QTest::newRow(qPrintable(QString(field) + " Return")) << QString(field) << int(Qt::Key_Return);
      QTest::newRow(qPrintable(QString(field) + " Enter")) << QString(field) << int(Qt::Key_Enter);
    }
    QTest::newRow("button Space") << QString("joinButton") << int(Qt::Key_Space);
  }
  void joinKeys() {
    QFETCH(QString, field);
    QFETCH(int, key);
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<QQuickItem*>("meetingNumber")->setProperty("text", "123456789");
    auto* input = window->findChild<QQuickItem*>(field);
    QVERIFY(input);
    input->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key(key));
    QTRY_VERIFY(controller.inMeeting());
    QCOMPARE(controller.participants()[0].toMap()["name"].toString(), "Omarchy User");
    QTest::keyClick(window, Qt::Key_P);
    QVERIFY(window->property("rightPanelOpen").toBool());
  }
  void tabOrder() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->findChild<QQuickItem*>("meetingNumber")->setProperty("text", "123456789");
    window->findChild<QQuickItem*>("meetingNumber")->forceActiveFocus(Qt::TabFocusReason);
    for (const auto* name : {"passcode", "displayName", "joinMuted", "cameraOff", "joinButton"}) {
      QTest::keyClick(window, Qt::Key_Tab);
      QCOMPARE(window->activeFocusItem()->objectName(), QString(name));
    }
  }
  void visibleVideoDemand() {
    qputenv("OMAROOM_PERF_SCENARIO", "gallery");
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Demand", true, false);
    QTRY_VERIFY(controller.inMeeting());
    // Recreating equivalent-size tiles every 50 ms must not starve the debounce.
    QTimer churn;
    bool talking = false;
    connect(&churn, &QTimer::timeout, &controller, [&] {
      talking = !talking;
      zc::Participant self{1, "Demand", true, true, false, true, true};
      self.talking = talking;
      controller.on_participants({self, {2, "Ada", false, false, false, false, true}});
    });
    churn.start(50);
    VideoFrame frame;
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
    churn.stop();
    window->setProperty("galleryView", false);
    // Speaker view hides the local tile; the docked self view takes over its
    // stream and, like a tile, releases it while covered by Leave.
    QTRY_VERIFY(findVisible(window->contentItem(), "selfView"));
    window->setProperty("leaveConfirm", true);
    QTRY_VERIFY(!controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
    window->setProperty("leaveConfirm", false);
    window->setProperty("galleryView", true);
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, 0, &frame));
    const auto signature=qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
    qputenv("HYPRLAND_INSTANCE_SIGNATURE","");
    WindowActivity activity(window,&controller);
    QFile log(settings_.path()+"/omaroom/logs/latest"); QVERIFY(log.open(QIODevice::ReadOnly));
    const auto created=log.readAll().count("createRenderer"); QVERIFY(created>0);
    window->hide();
    QVERIFY(!controller.videoSuspended()); // Debounce, no eager unsubscribe.
    QTRY_VERIFY_WITH_TIMEOUT(controller.videoSuspended(),1600);
    QVERIFY(!controller.takeFrame(2, zc::StreamKind::Video, 0, &frame));
    window->show();
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(2, zc::StreamKind::Video, 0, &frame),200);
    QTest::qWait(600);
    QVERIFY(log.seek(0)); QCOMPARE(log.readAll().count("createRenderer"),created);
    qputenv("HYPRLAND_INSTANCE_SIGNATURE",signature);
    qunsetenv("OMAROOM_PERF_SCENARIO");
  }
  void immediateLinkProgressEscapeAndSetting() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.signIn();
    QTRY_COMPARE(controller.authState(), QString("Signed in"));
    controller.launchLink("zoomus://zoom.us/join?confno=123456789&pwd=link-pass");
    QVERIFY(controller.linkConnecting());
    QTRY_VERIFY(findVisible(window->contentItem(), "linkJoinProgress"));
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!controller.linkConnecting());
    QTest::qWait(220);
    QVERIFY(!controller.inMeeting());
    window->setProperty("rightPanelTab", 2);
    window->setProperty("rightPanelOpen", true);
    QTRY_VERIFY(findVisible(window->contentItem(), "joinLinksImmediatelySetting"));
    auto* setting = findVisible(window->contentItem(), "joinLinksImmediatelySetting");
    QVERIFY(controller.joinLinksImmediately());
    setting->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Space);
    QVERIFY(!controller.joinLinksImmediately());
  }
  void hiddenVideoViewsDoNotPinProducerPool() {
    AppController controller(true);
    QQuickWindow window;
    window.resize(320,180);
    // Gallery, speaker and filmstrip can retain different last frames while
    // hidden. Their uploaded GPU textures must not pin the producer's slots.
    std::vector<std::unique_ptr<I420VideoItem>> views;
    for (int i=0;i<4;++i) {
      auto item=std::make_unique<I420VideoItem>(window.contentItem());
      item->setSize(QSizeF(320,180));
      item->setUserId(0);
      item->setStreamKind(static_cast<int>(zc::StreamKind::Preview));
      item->setController(&controller);
      item->setVisible(false);
      views.push_back(std::move(item));
    }
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    uint8_t bytes[24]{};
    zc::Frame frame{4,4,bytes,bytes+16,bytes+20,4,2};
    for (auto& view:views) {
      view->setVisible(true);
      for (int i=0;i<5;++i) {
        controller.on_frame(0,zc::StreamKind::Preview,frame);
        QTest::qWait(40);
      }
      const auto stats=controller.streamTelemetry(1).join(' ');
      QVERIFY2(!stats.contains("uploaded_fps=0.00 "),qPrintable(stats));
      QVERIFY2(stats.contains("pinned=0 "),qPrintable(stats));
      view->setVisible(false);
    }
  }
  void playoutDrainsAtSwaps() {
    AppController controller(true);
    controller.setMediaSetting("smoothPlayout",1);
    QQuickWindow window;
    window.resize(320,180);
    I420VideoItem item(window.contentItem());
    item.setSize(QSizeF(320,180));
    item.setUserId(42);
    item.setStreamKind(static_cast<int>(zc::StreamKind::Share));
    item.setController(&controller);
    connect(&window,&QQuickWindow::frameSwapped,&controller,&AppController::framesSwapped,Qt::DirectConnection);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    uint8_t bytes[24]{};
    zc::Frame frame{4,4,bytes,bytes+16,bytes+20,4,2};
    QElapsedTimer timer; timer.start();
    for (int i=0;i<12;++i) {
      const qint64 due=i*33+(i%4==2?34:0);
      while (timer.elapsed()<due) QTest::qWait(1);
      frame.timestamp_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
      frame.sender_timestamp_ms=10000+static_cast<uint64_t>(i*33);
      controller.on_frame(42,zc::StreamKind::Share,frame);
    }
    QVERIFY(controller.pendingFrame(42,zc::StreamKind::Share));
    // No more callbacks: swap-driven updates must still drain the due queue.
    QTRY_VERIFY_WITH_TIMEOUT(!controller.pendingFrame(42,zc::StreamKind::Share),1000);
    const auto telemetry=controller.streamTelemetry(1).join(' ');
    QVERIFY(telemetry.contains("playout=smooth"));
    QVERIFY(!telemetry.contains("presented_samples=0 "));
    controller.on_stream_end(42,zc::StreamKind::Share);
    QTRY_VERIFY(!controller.pendingFrame(42,zc::StreamKind::Share));
  }
  void qualitySettingsKeys() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine,controller);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->setProperty("rightPanelTab",2);
    window->setProperty("rightPanelOpen",true);
    QTRY_VERIFY(findVisible(window->contentItem(),"mediaSetting_hd"));
    auto* button=findVisible(window->contentItem(),"mediaSetting_hd");
    QVERIFY(button->width()<window->width()/2);
    const int old=controller.mediaSettings().value("hd").toInt();
    button->forceActiveFocus();
    QTest::keyClick(window,Qt::Key_Return);
    QCOMPARE(controller.mediaSettings().value("hd").toInt(),old?0:1);
    auto* graphics=findVisible(window->contentItem(),"graphicsBackendSetting");
    QVERIFY(graphics);
    const auto originalGraphics=controller.graphicsBackend();
    graphics->forceActiveFocus();
    QTest::keyClick(window,Qt::Key_Return);
    QVERIFY(controller.graphicsBackend()!=originalGraphics);
    QVERIFY(controller.graphicsRestartRequired());
    QTRY_VERIFY(findVisible(window->contentItem(),"graphicsRestartNotice"));
    controller.setGraphicsBackend(originalGraphics);
    controller.setMediaSetting("hd",1);
    auto* smooth=findVisible(window->contentItem(),"mediaSetting_smoothPlayout");
    QVERIFY(smooth);
    smooth->forceActiveFocus();
    const int smoothing=controller.mediaSettings().value("smoothPlayout").toInt();
    QTest::keyClick(window,Qt::Key_Return);
    QCOMPARE(controller.mediaSettings().value("smoothPlayout").toInt(),smoothing?0:1);
  }
  void audioOnlyKey() {
    qputenv("OMAROOM_PERF_SCENARIO","gallery");
    AppController controller(true);
    controller.setGallerySelfView("equal");
    controller.setAudioOnly(false);
    QQmlApplicationEngine engine;
    load(engine,controller);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789","","Audio only",false,false);
    QTRY_VERIFY(controller.inMeeting());
    QTest::keyClick(window,Qt::Key_O);
    QTRY_VERIFY(controller.audioOnly());
    auto* tile=findVisible(window->contentItem(),"selfTile");
    QVERIFY(tile);
    QVERIFY(tile->findChild<QQuickItem*>("cameraOffPlaceholder")->isVisible());
    QVERIFY(!tile->findChild<QQuickItem*>("tileVideo")->isVisible());
    QTest::keyClick(window,Qt::Key_O);
    QTRY_VERIFY(!controller.audioOnly());
    qunsetenv("OMAROOM_PERF_SCENARIO");
  }
  void microphoneClipMarker() {
    qputenv("OMAROOM_PERF_CLIP", "1");
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_VERIFY(controller.selfAudioClipping());
    auto* meter = window->findChild<QQuickItem*>("selfMicMeter");
    QVERIFY(meter);
    auto* marker = meter->findChild<QQuickItem*>("peakMarker");
    QVERIFY(marker);
    QTRY_VERIFY(marker->isVisible());
    QCOMPARE(marker->x(), meter->width() - marker->width());
    QCOMPARE(marker->property("color").value<QColor>(), Theme().red());
    QTest::keyClick(window, Qt::Key_Comma);
    QTRY_VERIFY(findVisible(window->contentItem(), "microphoneClippingHint"));
    qunsetenv("OMAROOM_PERF_CLIP");
    QTRY_VERIFY(!controller.selfAudioClipping());
    QTRY_VERIFY(!findVisible(window->contentItem(), "microphoneClippingHint"));
  }
  void peopleShortcut() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    QVERIFY(!window->findChild<QQuickItem*>("peoplePane")); // Construct only on first open.
    QTest::keyClick(window, Qt::Key_P);
    QCOMPARE(window->property("rightPanelOpen").toBool(), true);
    auto* pane = window->findChild<QQuickItem*>("peoplePane");
    QVERIFY(pane);
    QTRY_VERIFY(pane->isVisible());
    QTRY_VERIFY(pane->width() > 300);
    QTest::keyClick(window, Qt::Key_P);
    QTRY_VERIFY(!pane->isVisible());
    QTest::keyClick(window, Qt::Key_A);
    QTRY_COMPARE(controller.aiCompanionStatus(), "On");
    QCOMPARE(controller.aiCompanionAction(), QStringLiteral("A: stop summary"));
    // A toggles: with the summary running (already on at join for a host)
    // the second press stops it instead of reporting "already on".
    QTest::keyClick(window, Qt::Key_A);
    QTRY_COMPARE(controller.aiCompanionStatus(), "Off");
    QCOMPARE(controller.aiCompanionLabel(), QStringLiteral("Summary stopped"));
    QCOMPARE(controller.aiCompanionAction(), QStringLiteral("A: start summary"));
    auto* ai = findVisible(window->contentItem(), "aiStatusButton");
    QVERIFY(ai);
    QVERIFY(QMetaObject::invokeMethod(ai, "clicked"));  // the button toggles the same way
    QTRY_COMPARE(controller.aiCompanionStatus(), "On");
  }
  void meetingFold() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.signIn();
    QTRY_COMPARE(controller.upcomingMeetings().size(), 5);
    QVERIFY(controller.hasMoreMeetings());
    auto* fold = window->findChild<QQuickItem*>("meetingFold");
    auto* panel = window->findChild<QQuickItem*>("startMeetingPanel");
    auto* scroll = window->findChild<QQuickItem*>("meetingsScroll");
    QVERIFY(fold && panel && scroll);
    // A tall window exposes unwanted stretch even with five substantial rows.
    window->resize(QSize(1440, 1500));
    QTRY_VERIFY(qAbs(scroll->height() - scroll->property("contentHeight").toReal()) < 1);
    QTRY_VERIFY(panel->height() < window->height() - 200);
    QTRY_VERIFY(qAbs(fold->mapToScene(QPointF()).y() -
      scroll->mapToScene(QPointF(0, scroll->height())).y() - 16) < 1);
    const auto collapsedHeight = panel->height();
    QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
    QTRY_VERIFY(panel->height() > collapsedHeight);
    QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
    QTRY_VERIFY(qAbs(panel->height() - collapsedHeight) < 1);
    for (const auto size : {QSize(1440, 900), QSize(980, 650)}) {
      window->resize(size);
      QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
      QTRY_COMPARE(controller.upcomingMeetings().size(), 12);
      QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
      for (const auto* name : {"joinButton", "personalMeetingButton", "instantMeetingButton", "meetingFold"}) {
        auto* item = window->findChild<QQuickItem*>(name);
        QVERIFY(item && item->isVisible());
        const auto bounds = item->mapRectToScene(item->boundingRect());
        QVERIFY(bounds.top() >= 0);
        QVERIFY(bounds.bottom() <= window->height());
      }
      QVERIFY(panel->mapRectToScene(panel->boundingRect()).bottom() <= window->height());
      QTest::keyClick(window, Qt::Key_M, Qt::AltModifier);
      QTRY_COMPARE(controller.upcomingMeetings().size(), 5);
      QCOMPARE(fold->property("text").toString(), "Show more · Alt+M");
    }
  }
  void startActions_data() {
    QTest::addColumn<QString>("action");
    QTest::addColumn<QString>("meetingId");
    QTest::newRow("personal") << "personal" << "123456789";
    QTest::newRow("instant") << "instant" << "555666777";
    QTest::newRow("scheduled-host") << "host" << "123456789";
    QTest::newRow("scheduled-guest") << "guest" << "987654321";
  }
  void startActions() {
    QFETCH(QString, action);
    QFETCH(QString, meetingId);
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.signIn();
    QTRY_COMPARE(controller.authState(), "Signed in");
    QTRY_COMPARE(controller.upcomingMeetings().size(), 5);
    QVERIFY(controller.upcomingMeetings()[0].toMap()["owned"].toBool());
    QVERIFY(!controller.upcomingMeetings()[1].toMap()["owned"].toBool());
    window->findChild<QQuickItem*>("displayName")->setProperty("text", "Scheduled host");
    if (action == "personal") QTest::keyClick(window, Qt::Key_P, Qt::AltModifier);
    else if (action == "instant") QTest::keyClick(window, Qt::Key_N, Qt::AltModifier);
    else controller.startListedMeeting(meetingId, "Scheduled host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QCOMPARE(controller.meetingId(), meetingId);
    QCOMPARE(controller.participants()[0].toMap()["name"].toString(), controller.signedInName());
    QVERIFY(controller.micMuted());
    QVERIFY(!controller.videoOn());
    QVERIFY(controller.meetingJoinUrl().contains("pwd="));
  }
  void audioTransmitWarning() {
    qputenv("OMAROOM_FAKE_SCENARIO", "audio-not-reaching");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine;
    load(engine,controller);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Audio check", false, true);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_COMPARE(controller.audioTxVerdict(), QString("NotReaching"));
    QTRY_VERIFY(findVisible(window->contentItem(), "audioTxBanner"));
    for (const int width : {900, 600, 360}) {
      window->resize(width,650);
      QTest::qWait(30);
      for (const auto* name : {"audioTxBanner", "reconnectAudioButton", "chooseTxMicrophoneButton", "dismissAudioTxButton", "zoomReceipt"}) {
        auto* item=findVisible(window->contentItem(),name);
        QVERIFY(item);
        const auto bounds=item->mapRectToScene(item->boundingRect());
        QVERIFY2(bounds.left()>=0 && bounds.right()<=width,name);
      }
    }
    window->resize(900,650);
    QTest::qWait(30);
    QCOMPARE(controller.sdkSendLevel(), 0);
    QCOMPARE(controller.audioJoinType(), QString("VOIP"));
    QVERIFY(!controller.sdkSelfMuted());
    // "Choose microphone" opens the Mute caret popover, not the settings tab.
    auto* choose=findVisible(window->contentItem(), "chooseTxMicrophoneButton");
    QVERIFY(choose); QVERIFY(QMetaObject::invokeMethod(choose,"clicked"));
    QTRY_VERIFY(findVisible(window->contentItem(), "popoverDeviceList"));
    QVERIFY(!window->property("rightPanelOpen").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!findVisible(window->contentItem(), "popoverDeviceList"));
    QVERIFY(!window->property("leaveConfirm").toBool());
    auto* dismiss=findVisible(window->contentItem(), "dismissAudioTxButton");
    QVERIFY(dismiss); QVERIFY(QMetaObject::invokeMethod(dismiss,"clicked"));
    QTRY_VERIFY(!findVisible(window->contentItem(), "audioTxBanner"));
    QCOMPARE(window->findChild<QQuickItem*>("zoomReceipt")->property("status").toString(), "fail");
    controller.reconnectAudio();
    QTRY_COMPARE(controller.audioTxVerdict(), QString("Sending"));
    QVERIFY(!controller.audioTxWarning());
    controller.leave();
  }
  void zoomReceiptTransitions_data() {
    QTest::addColumn<int>("failure");
    QTest::newRow("not-reaching") << int(zc::AudioTxVerdict::NotReaching);
    QTest::newRow("no-audio") << int(zc::AudioTxVerdict::NoAudio);
    QTest::newRow("mute-mismatch") << int(zc::AudioTxVerdict::MuteMismatch);
  }
  void zoomReceiptTransitions() {
    QFETCH(int, failure);
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_VERIFY(controller.selfAudioLevel() > 0); // Initial fake device setup completed.
    auto* receipt = window->findChild<QQuickItem*>("zoomReceipt");
    auto* glyph = window->findChild<QQuickItem*>("zoomReceiptGlyph");
    auto* label = window->findChild<QQuickItem*>("zoomReceiptLabel");
    auto* meter = window->findChild<QQuickItem*>("selfMicMeter");
    QVERIFY(receipt && glyph && label && meter);
    QVERIFY(!window->findChild<QQuickItem*>("sdkMicMeter"));
    QCOMPARE(receipt->property("status").toString(), "none");
    QVERIFY(!receipt->isVisible());
    // Inject backend events into the fake controller without its periodic
    // in-meeting samples racing the silence/failure transitions below.
    controller.on_state(zc::MeetingState::InMeeting, "receipt snapshot");
    QTRY_COMPARE(receipt->property("status").toString(), "muted");
    QTRY_COMPARE(receipt->width(), 52);
    QTRY_COMPARE(meter->width(), 96);
    QCOMPARE(glyph->opacity(), 0);
    QCOMPARE(label->opacity(), 0);
    zc::Participant self;
    self.id = 1; self.name = "Self"; self.is_self = true;
    self.audio_muted = false;
    controller.on_participants({self});
    QTRY_COMPARE(receipt->property("status").toString(), "pending");
    QCOMPARE(glyph->property("text").toString(), QString::fromUtf8("○"));
    QCOMPARE(glyph->opacity(), 1);
    QCOMPARE(label->opacity(), 1);
    zc::AudioTxSample sample;
    sample.sdk_muted = false; sample.join = zc::AudioJoin::Voip;
    sample.verdict = zc::AudioTxVerdict::Sending;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "ok");
    QVERIFY(window->property("zoomConfirmed").toBool());
    QCOMPARE(glyph->property("text").toString(), QString::fromUtf8("✓"));
    sample.verdict = zc::AudioTxVerdict::Idle;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(controller.audioTxVerdict(), "Idle");
    QCOMPARE(receipt->property("status").toString(), "ok"); // Silence keeps receipt.
    controller.on_audio_devices();
    QTRY_COMPARE(receipt->property("status").toString(), "pending");
    QVERIFY(!window->property("zoomConfirmed").toBool());
    sample.verdict = zc::AudioTxVerdict::Sending;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "ok");
    self.audio_muted = true;
    controller.on_participants({self});
    QTRY_COMPARE(receipt->property("status").toString(), "muted");
    QVERIFY(!window->property("zoomConfirmed").toBool());
    self.audio_muted = false;
    controller.on_participants({self});
    QTRY_COMPARE(receipt->property("status").toString(), "pending");
    sample.sdk_level = 10; // Fresh Sending notification after unmute.
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "ok");
    sample.verdict = static_cast<zc::AudioTxVerdict>(failure);
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "fail");
    QVERIFY(!window->property("zoomConfirmed").toBool());
    QCOMPARE(glyph->property("text").toString(), QString::fromUtf8("✕"));
    sample.verdict = zc::AudioTxVerdict::Idle;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(controller.audioTxVerdict(), "Idle");
    QVERIFY(controller.audioTxWarning()); // Warning outlives the current verdict.
    QCOMPARE(receipt->property("status").toString(), "fail");
    controller.dismissAudioTx();
    QVERIFY(!controller.audioTxWarning());
    QCOMPARE(receipt->property("status").toString(), "fail");
    sample.sdk_level = 0;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(controller.sdkSendLevel(), 0);
    QCOMPARE(receipt->property("status").toString(), "fail");
    // Fixed slots in every visible state, including an empty muted slot.
    for (const int width : {360, 1440}) {
      window->resize(width, 900);
      QTRY_COMPARE(receipt->width(), width == 360 ? 10 : 52);
      QTRY_COMPARE(meter->width(), width == 360 ? 40 : 96);
      QCOMPARE(label->isVisible(), width != 360);
      QVERIFY(glyph->isVisible());
      self.audio_muted = true;
      controller.on_participants({self});
      QTRY_COMPARE(receipt->property("status").toString(), "muted");
      QCOMPARE(receipt->width(), width == 360 ? 10 : 52);
      QCOMPARE(glyph->opacity(), 0);
      self.audio_muted = false;
      controller.on_participants({self});
      QTRY_COMPARE(receipt->property("status").toString(), "fail");
    }
    sample.verdict = zc::AudioTxVerdict::Sending;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "ok");
    controller.on_state(zc::MeetingState::Reconnecting, "receipt reconnect");
    QTRY_COMPARE(receipt->property("status").toString(), "none");
    QVERIFY(!receipt->isVisible());
    QVERIFY(!window->property("zoomConfirmed").toBool());
    controller.on_state(zc::MeetingState::InMeeting, "receipt resumed");
    QTRY_COMPARE(receipt->property("status").toString(), "pending");
    sample.sdk_level = 20;
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "ok");
    sample.verdict = static_cast<zc::AudioTxVerdict>(failure);
    controller.on_audio_tx(sample);
    QTRY_COMPARE(receipt->property("status").toString(), "fail");
    controller.on_state(zc::MeetingState::Ended, "receipt ended");
    QTRY_COMPARE(receipt->property("status").toString(), "none");
    QVERIFY(!window->property("zoomConfirmed").toBool());
    QVERIFY(!window->property("zoomReceiptFailed").toBool());
    QVERIFY(!receipt->isVisible());
  }
  void meterBindings() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto* meter = window->findChild<QQuickItem*>("selfMicMeter");
    QVERIFY(meter);
    QTRY_VERIFY(meter->property("level").toFloat() > 0);
    controller.join("123456789", "", "Meter", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(findVisible(window->contentItem(), "tileAudioLevel"));
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_P);
    QTRY_VERIFY(findVisible(window->contentItem(), "peopleAudioLevel"));
    QTRY_VERIFY(findVisible(window->contentItem(), "peopleAudioLevel")->property("level").toFloat() > 0);
    QVERIFY(controller.micMuted());
  }
  void copyMeetingLinkShortcut() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("https://us02web.zoom.us/j/123456789?pwd=Demo%2BPass", "", "Host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    QGuiApplication::clipboard()->setText("unchanged");
    QTest::keyClick(window, Qt::Key_L);
    QCOMPARE(QGuiApplication::clipboard()->text(), "unchanged");
    QTest::keyClick(window, Qt::Key_P);
    QTest::keyClick(window, Qt::Key_L);
    QCOMPARE(QGuiApplication::clipboard()->text(), "https://us02web.zoom.us/j/123456789?pwd=Demo%2BPass");
    QCOMPARE(window->property("toastText").toString(), "Link copied");
    QCOMPARE(controller.meetingId(), "123456789");
    QCOMPARE(controller.meetingPasscode(), "Demo+Pass");
    QTest::keyClick(window, Qt::Key_C);
    auto* input = window->findChild<QQuickItem*>("chatInput");
    QTRY_VERIFY(input->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_L);
    QCOMPARE(input->property("text").toString(), "l");
    controller.leave();
    QVERIFY(controller.meetingJoinUrl().isEmpty());
    QVERIFY(!controller.copyMeetingLink());
  }
  void typingDoesNotTriggerShortcuts() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_C);
    auto* input = window->findChild<QQuickItem*>("chatInput");
    QVERIFY(input);
    QTRY_VERIFY(input->isVisible());
    input->forceActiveFocus();
    const bool gallery = window->property("galleryView").toBool();
    QTest::keySequence(window, QKeySequence("M"));
    for (const auto key : {Qt::Key_V, Qt::Key_S, Qt::Key_P, Qt::Key_C, Qt::Key_G, Qt::Key_A, Qt::Key_H, Qt::Key_Comma})
      QTest::keyClick(window, key);
    QCOMPARE(input->property("text").toString().toLower(), "mvspcgah,");
    QVERIFY(controller.micMuted());
    QVERIFY(!controller.videoOn());
    QVERIFY(!controller.sharing());
    QCOMPARE(controller.aiCompanionStatus(), "Off");
    QCOMPARE(window->property("rightPanelTab").toInt(), 1);
    QCOMPARE(window->property("galleryView").toBool(), gallery);
    // Focusing a non-text control restores all meeting shortcuts.
    window->findChild<QQuickItem*>("autoAdmitToggle")->forceActiveFocus();
    QTRY_VERIFY(!window->property("textInputFocused").toBool());
    QTest::keyClick(window, Qt::Key_M);
    QTRY_VERIFY(!controller.micMuted());
    QTest::keyClick(window, Qt::Key_P);
    QCOMPARE(window->property("rightPanelTab").toInt(), 0);
    QVERIFY(window->property("rightPanelOpen").toBool());
  }
  void urlPrefill_data() {
    QTest::addColumn<bool>("alreadySignedIn");
    QTest::newRow("identity-before-qml") << true;
    QTest::newRow("identity-after-qml") << false;
  }
  void urlPrefill() {
    QFETCH(bool, alreadySignedIn);
    AppController controller(true);
    if (alreadySignedIn) {
      controller.signIn(); // Fake identity; never OAuth.
      QTRY_COMPARE(controller.authState(), "Signed in");
    }
    QQmlApplicationEngine engine;
    load(engine, controller, "https://us02web.zoom.us/j/987654321?pwd=Demo%2BPass", true);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QCOMPARE(window->findChild<QObject*>("meetingNumber")->property("text").toString(), "987654321");
    QCOMPARE(window->findChild<QObject*>("passcode")->property("text").toString(), "Demo+Pass");
    if (!alreadySignedIn) controller.signIn();
    QTRY_COMPARE(controller.meetingOwnership(), "You host this meeting");
    auto* badge = window->findChild<QQuickItem*>("ownershipBadge");
    QVERIFY(badge->isVisible());
    QCOMPARE(badge->property("text").toString(), "You host this meeting");
    QCOMPARE(window->findChild<QObject*>("displayName")->property("text").toString(), "Omaroom Test User");
    QTest::qWait(350); // A positional URL overrides even the fake auto-join demo.
    QCOMPARE(controller.meetingState(), "Ready to join");
    QVERIFY(controller.participants().isEmpty());
  }
  void raiseHand() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Hand host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    Theme theme;
    const auto selfHand = [&]() -> QQuickItem* {
      auto* tile = findVisible(window->contentItem(), "selfTile");
      return tile ? tile->findChild<QQuickItem*>("raisedHand") : nullptr;
    };
    QTest::keyClick(window, Qt::Key_H);
    QTRY_VERIFY(controller.participants()[0].toMap()["handRaised"].toBool());
    QTRY_VERIFY(selfHand() && selfHand()->isVisible());
    QCOMPARE(selfHand()->property("color").value<QColor>(), theme.magenta());
    QTest::keyClick(window, Qt::Key_P);
    const auto peopleHand = [&](uint id) -> QQuickItem* {
      std::function<QQuickItem*(QQuickItem*)> find = [&](QQuickItem* item) -> QQuickItem* {
        if (item->objectName() == "peopleHand" && item->isVisible() &&
            item->property("participantId").toUInt() == id) return item;
        for (auto* child : item->childItems()) if (auto* found = find(child)) return found;
        return nullptr;
      };
      return find(window->contentItem());
    };
    QTRY_VERIFY(peopleHand(1));
    QCOMPARE(peopleHand(1)->property("text").toString(), "󰹆 Hand");
    QCOMPARE(peopleHand(1)->property("color").value<QColor>(), theme.magenta());
    QTest::keyClick(window, Qt::Key_H);
    QTRY_VERIFY(!controller.participants()[0].toMap()["handRaised"].toBool());
    QTRY_VERIFY(selfHand() && !selfHand()->isVisible());
    // A remote SDK flag uses the same tile and People rendering.
    controller.on_participants({{1, "Hand host", true, true},
                               {2, "Remote hand", false, false, false, true, false, false, true}});
    QTRY_COMPARE(controller.participants().size(), 2);
    QTRY_VERIFY(peopleHand(2));
    QTRY_COMPARE(peopleHand(2)->property("text").toString(), "󰹆 Hand");
    QTRY_VERIFY(findVisible(window->contentItem(), "raisedHand"));
    QCOMPARE(findVisible(window->contentItem(), "raisedHand")->property("color").value<QColor>(), theme.magenta());
  }
  void externalMeetingOpensInBrowser() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    // Intercept the production opener: no browser is launched by this test.
    engine.globalObject().setProperty("openedBrowserUrl", QString());
    auto recorder = engine.evaluate("(function(url) { openedBrowserUrl = url; })");
    QVERIFY(window->setProperty("browserOpener", QVariant::fromValue(recorder)));
    controller.join("https://zoom.us/j/123456789?pwd=abc", "", "External", true, false);
    QTRY_VERIFY(controller.inMeeting());
    QVERIFY(controller.browserJoinUrl().isEmpty());
    // The SDK refuses another account's meeting with failure 63.
    controller.on_sdk_status(6, 63);
    controller.on_state(zc::MeetingState::Failed, "This meeting is on another Zoom account. MeetingFailCode=63");
    QTRY_COMPARE(controller.meetingState(), QString("Unable to join"));
    QCOMPARE(controller.browserJoinUrl(), QString("https://app.zoom.us/wc/join/123456789?pwd=abc"));
    QTRY_VERIFY(findVisible(window->contentItem(), "openInBrowserButton"));
    auto* button = findVisible(window->contentItem(), "openInBrowserButton");
    // The Column places the newly shown button on its next polish.
    QTRY_VERIFY(button->y() > 0);
    const auto point = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
    QTRY_COMPARE(engine.evaluate("openedBrowserUrl").toString(), controller.browserJoinUrl());
  }
  void chatLinks() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    // Intercept the production opener: no browser is launched by this test.
    engine.globalObject().setProperty("openedChatUrl", QString());
    auto recorder = engine.evaluate("(function(url) { openedChatUrl = url; })");
    QVERIFY(window->setProperty("chatLinkOpener", QVariant::fromValue(recorder)));
    controller.join("123456789", "", "Link test", true, false);
    QTRY_VERIFY(controller.inMeeting());
    const QString url = "https://example.slack.com/archives/C0123456789/p1700000000000000?a=1&b=2";
    controller.on_chat({2, "Ada", (url + ").").toStdString(), 2000, true});
    QTRY_COMPARE(controller.chatMessages().size(), 1);
    QVERIFY(controller.chatMessages().first().toMap()["richText"].toString().contains("<a href="));
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_C);
    QTRY_VERIFY(findVisible(window->contentItem(), "chatBody"));
    auto* body = findVisible(window->contentItem(), "chatBody");
    QTRY_VERIFY(body->height() > 0);
    QVERIFY(body->property("text").toString().contains("<a href="));
    QVERIFY(body->property("implicitWidth").toReal() > body->width());
    QVERIFY(body->height() > body->property("font").value<QFont>().pixelSize() * 1.5);
    // An actual plain pointer click exercises Qt's rich-text hit testing.
    const auto point = body->mapToScene(QPointF(8, 8)).toPoint();
    QTest::mouseMove(window, point);
    QTRY_COMPARE(body->property("hoveredLink").toString(), url);
    QVERIFY(body->property("text").toString().contains("text-decoration: underline"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
    QTRY_COMPARE(engine.evaluate("openedChatUrl").toString(), url);
    for (const auto* unsafe : {"file:///tmp/a", "javascript:alert(1)", "custom://example.com"}) {
      QVERIFY(QMetaObject::invokeMethod(window, "openChatLink", Q_ARG(QVariant, QString::fromLatin1(unsafe))));
      QCOMPARE(engine.evaluate("openedChatUrl").toString(), url);
    }
    controller.leave();
  }
  void chatSelection() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Select test", true, false);
    QTRY_VERIFY(controller.inMeeting());
    controller.on_chat({2, "Ada", "selectable words in a chat message", 2000, true});
    QTRY_COMPARE(controller.chatMessages().size(), 1);
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_C);
    auto* input = window->findChild<QQuickItem*>("chatInput");
    QTRY_VERIFY(input->hasActiveFocus());
    QTRY_VERIFY(findVisible(window->contentItem(), "chatBody"));
    auto* body = findVisible(window->contentItem(), "chatBody");
    QTRY_VERIFY(body->height() > 0);
    // A plain mouse drag selects text instead of flicking the list.
    const qreal y = body->height() / 2;
    const auto from = body->mapToScene(QPointF(1, y)).toPoint();
    const auto to = body->mapToScene(QPointF(body->width() * 0.6, y)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from);
    for (int step = 1; step <= 10; ++step)
      QTest::mouseMove(window, from + (to - from) * step / 10);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
    const QString selected = body->property("selectedText").toString();
    QVERIFY2(selected.startsWith("selectable"), qPrintable(selected));
    // Selecting does not steal focus from the composer.
    QVERIFY(input->hasActiveFocus());
    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    QTRY_COMPARE(QGuiApplication::clipboard()->text(), selected);
    QCOMPARE(input->property("text").toString(), QString());
    // Off the composer, meeting keys still work and Ctrl+C still copies.
    window->findChild<QQuickItem*>("stage")->forceActiveFocus();
    QTRY_VERIFY(!input->hasActiveFocus());
    QVERIFY(!window->property("textInputFocused").toBool());
    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    QTRY_COMPARE(QGuiApplication::clipboard()->text(), selected);
    QVERIFY(window->property("rightPanelOpen").toBool());
    QTest::keyClick(window, Qt::Key_C);
    QTRY_VERIFY(!window->property("rightPanelOpen").toBool());
    controller.leave();
  }
  void chatFlow() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Chat host", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    auto* button = findVisible(window->contentItem(), "chatButton");
    QVERIFY(button);
    // Use the fake's actual periodic remote message, not an injected message.
    QTRY_VERIFY_WITH_TIMEOUT(controller.chatUnread() > 0, 12000);
    QCOMPARE(button->property("badgeCount").toInt(), controller.chatUnread());
    QCOMPARE(controller.chatMessages().last().toMap()["sender"].toString(), "Ada");
    QVERIFY(controller.chatMessages().last().toMap()["timestamp"].toLongLong() > 0);
    QTest::keyClick(window, Qt::Key_C);
    auto* input = window->findChild<QQuickItem*>("chatInput");
    QTRY_VERIFY(input->hasActiveFocus());
    QCOMPARE(controller.chatUnread(), 0);
    QTRY_VERIFY(findVisible(window->contentItem(), "chatTime"));
    auto* time = findVisible(window->contentItem(), "chatTime");
    QCOMPARE(time->property("text").toString(), QDateTime::fromMSecsSinceEpoch(
      controller.chatMessages().last().toMap()["timestamp"].toLongLong()).toString("hh:mm"));
    input->setProperty("text", "First line");
    QTest::keyClick(window, Qt::Key_End);
    QTest::keyClick(window, Qt::Key_Return, Qt::ShiftModifier);
    for (char character : std::string("Second line")) QTest::keyClick(window, character);
    QCOMPARE(input->property("text").toString(), "First line\nSecond line");
    const auto count = controller.chatMessages().size();
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_COMPARE(controller.chatMessages().size(), count + 1);
    QCOMPARE(controller.chatMessages().last().toMap()["text"].toString(), "First line\nSecond line");
    QCOMPARE(input->property("text").toString(), "");
    QCOMPARE(controller.chatUnread(), 0);
    QTest::keyClick(window, Qt::Key_Escape);
    QVERIFY(!window->property("rightPanelOpen").toBool());
    QVERIFY(!window->property("leaveConfirm").toBool());
    QVERIFY(controller.inMeeting());
    controller.on_chat({2, "Ada", "Closed pane", 2000, true});
    QTRY_COMPARE(controller.chatUnread(), 1);
    controller.sendChat("Self echo while closed");
    QTRY_COMPARE(controller.chatMessages().last().toMap()["sender"].toString(), "Chat host");
    QCOMPARE(controller.chatUnread(), 1);
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
    QCOMPARE(controller.chatUnread(), 0);
  }
  void statusColors() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    Theme theme;
    auto* ai = findVisible(window->contentItem(), "aiStatusButton");
    auto* mic = window->findChild<QObject*>("micStatus");
    QVERIFY(ai);
    QVERIFY(mic);
    QCOMPARE(ai->property("glyphColor").value<QColor>(), theme.muted());
    controller.on_ai_companion(false, "smart_summary state=EnabledButNotStarted event=test call=StartSmartSummary SDKError=0 (SDKERR_SUCCESS)");
    QTRY_COMPARE(ai->property("glyphColor").value<QColor>(), theme.yellow());
    controller.on_ai_companion(true, "smart_summary state=Started event=test call=none SDKError=none");
    QTRY_COMPARE(ai->property("glyphColor").value<QColor>(), theme.green());
    controller.on_participants({{1, "Self", true, true, false, false, false}});
    QTRY_COMPARE(mic->property("text").toString(), "MIC LIVE");
    QCOMPARE(mic->property("color").value<QColor>(), theme.green());
  }
  void selfCameraShortcut() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Camera self", true, true);
    QTRY_VERIFY(controller.inMeeting());
    QTest::qWait(100); // Initial audio/media preferences have been applied.
    window->contentItem()->forceActiveFocus();
    const auto self = [&]() { return findVisible(window->contentItem(), "selfTile"); };
    QTRY_VERIFY(self());
    QVERIFY(self()->findChild<QQuickItem*>("cameraOffPlaceholder")->isVisible());
    QTest::keyClick(window, Qt::Key_Comma);
    QTRY_VERIFY(findVisible(window->contentItem(), "cameraDevice"));
    auto* device = findVisible(window->contentItem(), "cameraDevice");
    QVERIFY(device->property("selected").toBool());
    QCOMPARE(device->findChild<QQuickItem*>("deviceName")->property("text").toString(), QString("Synthetic camera"));
    controller.on_error("UnmuteVideo failed: no camera / device busy");
    auto* cameraError = window->findChild<QQuickItem*>("cameraError");
    QTRY_VERIFY(cameraError->isVisible());
    QVERIFY(cameraError->property("text").toString().contains("device busy"));
    QTest::keyClick(window, Qt::Key_Comma);
    VideoFrame frame;
    quint64 sequence = 0;
    for (int cycle = 0; cycle < 2; ++cycle) {
      QTest::keyClick(window, Qt::Key_V);
      QTRY_VERIFY(controller.videoOn());
      QTRY_VERIFY(self()->findChild<QQuickItem*>("tileVideo")->isVisible());
      QCOMPARE(self()->findChild<QObject*>("tileVideo")->property("streamKind").toInt(), 2);
      QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
      sequence = frame.sequence;
      QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
      sequence = frame.sequence; // Frames advance, including after restart.
      QTest::keyClick(window, Qt::Key_V);
      QTRY_VERIFY(!controller.videoOn());
      QTRY_VERIFY(self()->findChild<QQuickItem*>("cameraOffPlaceholder")->isVisible());
      QVERIFY(!self()->findChild<QQuickItem*>("tileVideo")->isVisible());
    }
  }
  // 2026-10-13: as a non-host, the self tile showed only the letter avatar
  // while the camera was being sent, because the SDK refuses a raw renderer
  // on our own user ID without the host's recording privilege. The self tile
  // must show live video before the host approves; remote tiles keep the
  // existing permission placeholder.
  void nonHostSelfPreview() {
    qputenv("OMAROOM_FAKE_SCENARIO", "nonhost");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Alex", true, false);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_COMPARE(controller.videoPermissionState(), QStringLiteral("NeedsHostPermission"));
    QTRY_VERIFY(!controller.localIsHost());
    QTRY_VERIFY(controller.videoOn());
    const auto self = [&]() { return findVisible(window->contentItem(), "selfTile"); };
    QTRY_VERIFY(self());
    QTRY_VERIFY(self()->findChild<QQuickItem*>("tileVideo")->isVisible());
    QVERIFY(!self()->findChild<QQuickItem*>("permissionPlaceholder")->isVisible());
    VideoFrame frame;
    quint64 sequence = 0;
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
    sequence = frame.sequence;
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
    sequence = frame.sequence;
    // Remote tiles keep the existing permission UX and receive no frames.
    QTRY_VERIFY(findVisible(window->contentItem(), "permissionPlaceholder"));
    QTest::qWait(300);
    for (zc::UserId id = 2; id <= 4; ++id)
      QVERIFY(!controller.takeFrame(id, zc::StreamKind::Video, 0, &frame));
    // Approval does not interrupt the self tile and brings remote video in.
    controller.requestVideoPermission();
    QTRY_COMPARE(controller.videoPermissionState(), QStringLiteral("Granted"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(2, zc::StreamKind::Video, 0, &frame), 3000);
    QTRY_VERIFY(controller.takeFrame(0, zc::StreamKind::Preview, sequence, &frame));
    QVERIFY(!findVisible(window->contentItem(), "permissionPlaceholder"));
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
  }
  // 2026-12-10: a host/co-host of a meeting this account does not own never
  // saw remote video. Zoom refuses raw recording with WRONG_USAGE; nothing
  // requested the privilege, the tile hid itself for hosts and the controller
  // ignored a host's request. The co-host now requests automatically, sees
  // why video is missing, and can retry from the tile.
  void cohostVideoPermission() {
    qputenv("OMAROOM_FAKE_SCENARIO", "cohost");
    qputenv("OMAROOM_PERF_SCENARIO", "two");  // Ada on stage, not sharing: full-size tile
    struct Unset { ~Unset() { qunsetenv("OMAROOM_PERF_SCENARIO"); } } unset;
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Alex", true, false);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(controller.localIsHost());  // co-host
    QTRY_COMPARE(controller.videoPermissionState(), QStringLiteral("Requested"));
    QTRY_VERIFY(findVisible(window->contentItem(), "permissionPlaceholder"));
    QVERIFY(!controller.videoPermissionRetry());  // already pending
    QTRY_COMPARE_WITH_TIMEOUT(controller.videoPermissionState(), QStringLiteral("Denied"), 5000);
    QVERIFY(controller.videoPermissionRetry());
    QQuickItem* button = nullptr;
    QTRY_VERIFY((button = findVisible(window->contentItem(), "permissionButton")));
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_COMPARE(controller.videoPermissionState(), QStringLiteral("Granted"));
    VideoFrame frame;
    QTRY_VERIFY_WITH_TIMEOUT(controller.takeFrame(2, zc::StreamKind::Video, 0, &frame), 3000);
    QTRY_VERIFY(!findVisible(window->contentItem(), "permissionPlaceholder"));
    controller.leave();
    QTRY_VERIFY(!controller.inMeeting());
  }
  void leaveKeys_data() {
    QTest::addColumn<int>("key");
    QTest::newRow("Return") << int(Qt::Key_Return);
    QTest::newRow("Space") << int(Qt::Key_Space);
  }
  void leaveKeys() {
    QFETCH(int, key);
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto* meeting = window->findChild<QQuickItem*>("meetingNumber");
    auto* name = window->findChild<QQuickItem*>("displayName");
    meeting->setProperty("text", "987654321");
    name->setProperty("text", "Remember me");
    meeting->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(controller.inMeeting());
    QTest::keyClick(window, Qt::Key_Escape);
    QCOMPARE(window->activeFocusItem()->objectName(), "stayButton");
    QTest::keyClick(window, Qt::Key_Tab);
    QCOMPARE(window->activeFocusItem()->objectName(), "leaveButton");
    QTest::keyClick(window, Qt::Key_Tab);
    QCOMPARE(window->activeFocusItem()->objectName(), "stayButton");
    QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
    QCOMPARE(window->activeFocusItem()->objectName(), "leaveButton");
    QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
    QCOMPARE(window->activeFocusItem()->objectName(), "stayButton");
    QTest::keyClick(window, Qt::Key(key));
    QVERIFY(!window->property("leaveConfirm").toBool());
    QVERIFY(controller.inMeeting());
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Escape); // Escape on Leave still means Stay.
    QVERIFY(!window->property("leaveConfirm").toBool());
    QVERIFY(controller.inMeeting());
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key(key));
    QVERIFY(!controller.inMeeting()); // Synchronous guard before SDK acknowledgement.
    controller.leave(); // Repeat while Leaving / callback queued.
    QTRY_COMPARE(controller.meetingState(), "Meeting ended");
    controller.leave(); // Terminal-state request must not emit another Leave.
    QVERIFY(window->property("showingEnded").toBool());
    QVERIFY(window->findChild<QQuickItem*>("meetingStatePane")->isVisible());
    QTRY_VERIFY(window->findChild<QQuickItem*>("prejoinPane")->isVisible());
    QCOMPARE(meeting->property("text").toString(), "987654321");
    QCOMPARE(name->property("text").toString(), "Remember me");
    QCOMPARE(window->activeFocusItem(), meeting);
    QFile log(settings_.path() + "/omaroom/logs/latest");
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto contents = log.readAll();
    QVERIFY(contents.contains("[state] Meeting ended:"));
    QCOMPARE(contents.count("Leave SDKError="), 1);
    QVERIFY(!contents.contains("[error]"));
  }
  void selfTileRoleAndName() {
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Alex with a longer name", true, true);
    QTRY_VERIFY(controller.inMeeting());
    const auto visibleSelf = [window]() -> QQuickItem* {
      return findVisible(window->contentItem(), QStringLiteral("selfTile"));
    };
    QTRY_VERIFY(visibleSelf());
    QCOMPARE(visibleSelf()->findChild<QObject*>("participantName")->property("text").toString(), "Alex with a longer name (you)");
    QCOMPARE(visibleSelf()->findChild<QObject*>("roleTag")->property("role").toString(), "Host");
    const auto name = [&]() { return visibleSelf()->findChild<QQuickItem*>("participantName"); };
    // The fake initially shares: a 220px filmstrip legitimately elides this name.
    // Use the gallery to reproduce the roomy tile from the live report.
    QTest::qWait(100);
    controller.on_participants({{1, "Alex with a longer name", true, true, false}});
    QTRY_COMPARE(controller.shareUser(), 0U);
    QTRY_VERIFY(name()->width() >= name()->implicitWidth());
    auto* tag = visibleSelf()->findChild<QQuickItem*>("roleTag");
    QVERIFY(tag->x() >= name()->x() + name()->width());
    controller.on_participants({{1, "Renamed self", true, false, true}});
    QTRY_VERIFY(visibleSelf());
    QTRY_COMPARE(visibleSelf()->findChild<QObject*>("roleTag")->property("role").toString(), "Co-host");
    QCOMPARE(visibleSelf()->findChild<QObject*>("participantName")->property("text").toString(), "Renamed self (you)");
  }
  void speakingChangesPreserveVideoDelegates() {
    qputenv("OMAROOM_PERF_SCENARIO","two");
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine,controller);
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789","","Self",true,true);
    QTRY_VERIFY(controller.inMeeting());
    QTRY_VERIFY(findVisible(window->contentItem(),"participantTile"));
    QPointer<QQuickItem> tile=findVisible(window->contentItem(),"participantTile");
    QPointer<QObject> video=tile->findChild<QObject*>("tileVideo");
    QVERIFY(video);
    zc::Participant self{1,"Self",true,true,false,true,true};
    zc::Participant remote{2,"Ada",false,false,false,false,true};
    for (int n=0;n<6;++n) {
      remote.talking=n%2==0;
      remote.name=n%2==0?"Speaking":"Quiet";
      controller.on_participants({self,remote});
      controller.on_active_speaker(remote.talking?2:1);
      QTRY_COMPARE(controller.participants().at(1).toMap().value("name").toString(),QString::fromStdString(remote.name));
      QVERIFY(tile); QVERIFY(video);
      QCOMPARE(findVisible(window->contentItem(),"participantTile"),tile.data());
      QCOMPARE(tile->findChild<QObject*>("tileVideo"),video.data());
      QCOMPARE(tile->property("participant").toMap().value("talking").toBool(),remote.talking);
    }
    // A join and a departure must leave the surviving participant's tile intact.
    controller.on_participants({self,remote,{3,"Guest",false,false,false,false,true}});
    QTRY_COMPARE(controller.participants().size(),3);
    QVERIFY(tile); QVERIFY(video);
    controller.on_participants({self,remote});
    QTRY_COMPARE(controller.participants().size(),2);
    QVERIFY(tile); QVERIFY(video);
    qunsetenv("OMAROOM_PERF_SCENARIO");
  }
  // A: Mute caret popover. D toggles; 1-9 pick and keep it open; null sinks
  // hidden, HDMI collapsed; T tests the speaker; Esc closes without Leave.
  void devicePopoverKeys() {
    clearAudioPreferences();
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    controller.join("123456789", "", "Devices", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    QVERIFY(findVisible(window->contentItem(), "muteButtonCaret"));
    QTest::keyClick(window, Qt::Key_D);
    QTRY_VERIFY(findVisible(window->contentItem(), "popoverDeviceList"));
    auto* list = findVisible(window->contentItem(), "popoverDeviceList");
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);
    // The popover sits above the bar, left-aligned with the Mute control.
    auto* mute = findVisible(window->contentItem(), "muteButton");
    auto* popover = window->findChild<QObject*>("devicePopover");
    QVERIFY(popover);
    const auto muteRect = mute->mapRectToScene(mute->boundingRect());
    QVERIFY(qAbs(popover->property("x").toReal() - muteRect.left()) < 2);
    QVERIFY(popover->property("y").toReal() + popover->property("height").toReal() <= muteRect.top());
    const QStringList names = rowNames(list);
    QVERIFY2(names.contains("Elgato Wave XLR MK.2") && names.contains("OBSBOT Meet 2") && names.contains("Laptop microphones"), qPrintable(names.join("|")));
    QVERIFY(!names.join("|").contains("Null Sink"));
    QVERIFY(names.contains("3 HDMI / DisplayPort outputs"));
    QVERIFY(findVisible(list, "hiddenSpeakers")->property("text").toString().contains("Null Sink For WaveXLR Source"));
    shot(window, "A-popover");
    // SYSTEM DEFAULT marks the PipeWire default (fake: Wave), separate from selection.
    QCOMPARE(countVisible(list, "systemDefaultTag"), 2);
    // Only the selected mic carries the meter; only the selected speaker Test.
    QCOMPARE(countVisible(list, "deviceMeter"), 1);
    QCOMPARE(countVisible(list, "speakerTestButton"), 1);
    const QString obsbot("alsa_input.usb-Remo_Tech_Co.__Ltd._OBSBOT_Meet_2-02.analog-stereo");
    QTest::keyClick(window, Qt::Key_2);
    QTRY_COMPARE(controller.selectedMicrophone(), obsbot);
    QVERIFY(findVisible(window->contentItem(), "popoverDeviceList"));
    QCOMPARE(QSettings(omaroom::settingsPath(), QSettings::IniFormat).value("audio/microphone").toString(), obsbot);
    // Up + Return re-picks the Wave; Tab moves focus into SPEAKER.
    QTest::keyClick(window, Qt::Key_Up);
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(controller.selectedMicrophone().startsWith("alsa_input.usb-Elgato"));
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_COMPARE(controller.selectedSpeaker(), QString("omarchy_speaker_tuning"));
    // + expands the HDMI group in place.
    QTest::keyClick(window, Qt::Key_Plus);
    QTRY_VERIFY(rowNames(list).contains("HDMI / DisplayPort 2 Output"));
    shot(window, "A-popover-speakers-expanded");
    // T plays (and here, finishes) the local chime on the selected speaker.
    QTest::keyClick(window, Qt::Key_T);
    QTRY_VERIFY(controller.speakerTestActive());
    QTRY_VERIFY(findVisible(list, "speakerTestButton")->property("text").toString().contains("Stop"));
    shot(window, "A-popover-testing");
    QTRY_VERIFY_WITH_TIMEOUT(!controller.speakerTestActive(), 4000);
    QTRY_VERIFY(findVisible(list, "speakerTestNote"));
    // M still mutes with the popover open; Esc closes it without Leave.
    QTest::keyClick(window, Qt::Key_M);
    QTRY_VERIFY(!controller.micMuted());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!findVisible(window->contentItem(), "popoverDeviceList"));
    QVERIFY(!window->property("leaveConfirm").toBool());
    // The caret is its own hit area and survives the compact bar.
    window->resize(420, 650);
    QTRY_VERIFY(window->findChild<QQuickItem*>("bottomBar")->property("presentation").toInt() >= 2);
    auto* caret = findVisible(window->contentItem(), "muteButtonCaret");
    QVERIFY(caret);
    QVERIFY(caret->mapRectToScene(caret->boundingRect()).right() <= 420);
    QTest::qWait(300);  // A press that just closed the popover must not reopen it.
    QVERIFY(QMetaObject::invokeMethod(caret, "clicked"));
    QTRY_VERIFY(findVisible(window->contentItem(), "popoverDeviceList"));
    shot(window, "A-popover-compact");
    auto* all = findVisible(window->contentItem(), "allAudioSettings");
    QVERIFY(all); QVERIFY(QMetaObject::invokeMethod(all, "clicked"));
    QTRY_VERIFY(window->property("rightPanelOpen").toBool());
    QCOMPARE(window->property("rightPanelTab").toInt(), 2);
    controller.leave();
    clearAudioPreferences();
  }
  // P: join card Devices block; D expands lists in place (D/Esc collapse).
  void joinCardDevices() {
    clearAudioPreferences();
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_VERIFY(findVisible(window->contentItem(), "joinMicSummary"));
    QVERIFY(findVisible(window->contentItem(), "joinMicMeter"));
    QVERIFY(findVisible(window->contentItem(), "joinSpeakerTest"));
    QVERIFY(!findVisible(window->contentItem(), "joinDevicesStarting"));
    shot(window, "P-join-summary");
    auto* card = findVisible(window->contentItem(), "joinCard");
    auto* devices = findVisible(window->contentItem(), "joinDevices");
    auto* muted = findVisible(window->contentItem(), "joinMuted");
    QVERIFY(devices->mapToScene(QPointF()).y() < muted->mapToScene(QPointF()).y());
    // D needs no text focus.
    auto* number = findVisible(window->contentItem(), "meetingNumber");
    number->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_D);
    QVERIFY(!findVisible(window->contentItem(), "joinDeviceLists"));
    number->setProperty("text", "");
    findVisible(window->contentItem(), "joinButton")->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_D);
    QTRY_VERIFY(findVisible(window->contentItem(), "joinDeviceLists"));
    QVERIFY(!findVisible(window->contentItem(), "joinMicSummary"));
    QVERIFY(card->height() >= devices->height());
    shot(window, "P-join-expanded");
    QTest::keyClick(window, Qt::Key_3);
    QTRY_COMPARE(controller.selectedMicrophone(), QString("alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source"));
    QTest::keyClick(window, Qt::Key_T);
    QTRY_VERIFY(controller.speakerTestActive());
    QTest::keyClick(window, Qt::Key_T);
    QTRY_VERIFY(!controller.speakerTestActive());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!findVisible(window->contentItem(), "joinDeviceLists"));
    QTRY_VERIFY(findVisible(window->contentItem(), "joinMicSummary"));
    QVERIFY(findVisible(window->contentItem(), "joinMicSummary")->findChild<QQuickItem*>("joinMicMeter"));
    clearAudioPreferences();
  }
  // S3 + persistence: before SDK lists exist, the join card shows the
  // remembered device; a link join that skips the card still applies it.
  void rememberedDeviceAppliedBeforeListsAndOnLinkJoin() {
    clearAudioPreferences();
    const QString obsbot("alsa_input.usb-Remo_Tech_Co.__Ltd._OBSBOT_Meet_2-02.analog-stereo");
    {
      QSettings settings(omaroom::settingsPath(), QSettings::IniFormat);
      settings.setValue("audio/microphone", obsbot);
      settings.setValue("audio/microphoneName", "OBSBOT Meet 2 Analog Stereo");
      settings.setValue("audio/speaker", "omarchy_speaker_tuning");
      settings.setValue("audio/speakerName", "Laptop Speakers");
      settings.setValue("join/linksImmediately", true);
    }
    qputenv("OMAROOM_FAKE_SCENARIO", "audio-starting");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_VERIFY(findVisible(window->contentItem(), "joinDevicesStarting"));
    QCOMPARE(controller.audioDeviceStatus(), QString("starting"));
    QCOMPARE(controller.preferredMicrophoneName(), QString("OBSBOT Meet 2"));
    shot(window, "P-join-starting");
    // Never an empty box: the pane shows the starting state, not empty lists.
    QTest::keyClick(window, Qt::Key_Comma);
    QTRY_VERIFY(findVisible(window->contentItem(), "audioStarting"));
    shot(window, "S3-pane-starting");
    QCOMPARE(countVisible(findVisible(window->contentItem(), "paneDeviceList"), "deviceRow"), 0);
    QTest::keyClick(window, Qt::Key_Escape);
    controller.signIn();
    QTRY_COMPARE(controller.authState(), QString("Signed in"));
    controller.launchLink("zoomus://zoom.us/join?confno=123456789&pwd=link-pass");
    QTRY_VERIFY(controller.inMeeting());
    QTRY_COMPARE(controller.audioDeviceStatus(), QString("ready"));
    QTRY_COMPARE(controller.selectedMicrophone(), obsbot);
    QCOMPARE(controller.selectedSpeaker(), QString("omarchy_speaker_tuning"));
    controller.leave();
    clearAudioPreferences();
  }
  // S1/S2: unplug falls back loudly, the preferred device returns with Undo,
  // a new device is offered (U) and never switched to on its own.
  void deviceHotplugToasts() {
    clearAudioPreferences();
    qputenv("OMAROOM_FAKE_SCENARIO", "devices");
    AppController controller(true);
    qunsetenv("OMAROOM_FAKE_SCENARIO");
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    const QString wave("alsa_input.usb-Elgato_Elgato_Wave_XLR_MK.2_FAKE-00.analog-stereo");
    QTRY_VERIFY(!controller.microphones().isEmpty());
    controller.selectMicrophone(wave);
    controller.join("123456789", "", "Hotplug", true, true);
    QTRY_VERIFY(controller.inMeeting());
    window->contentItem()->forceActiveFocus();
    QTRY_VERIFY_WITH_TIMEOUT(controller.deviceNoticeText().contains("disconnected"), 5000);
    QVERIFY(controller.deviceNoticeText().contains("now using Laptop microphones"));
    QCOMPARE(controller.deviceNoticeKey(), QString("D"));
    QTRY_VERIFY(findVisible(window->contentItem(), "deviceNotice"));
    shot(window, "S1-fallback-toast");
    QTest::keyClick(window, Qt::Key_D);
    QTRY_VERIFY(findVisible(window->contentItem(), "popoverDeviceList"));
    shot(window, "S1-popover-preferred-missing");
    QTest::keyClick(window, Qt::Key_Escape);
    // The missing preference stays listed, dimmed and tagged PREFERRED.
    const auto first = controller.microphones().first().toMap();
    QCOMPARE(first.value("id").toString(), wave);
    QVERIFY(!first.value("present").toBool() && first.value("preferred").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(controller.deviceNoticeText().contains("is back"), 5000);
    QCOMPARE(controller.deviceNoticeTone(), QString("good"));
    QCOMPARE(controller.deviceNoticeAction(), QString("Undo"));
    shot(window, "S2-switched-back-toast");
    QTRY_COMPARE(controller.selectedMicrophone(), wave);
    QTRY_VERIFY_WITH_TIMEOUT(controller.deviceNoticeText().contains("Jabra Evolve2 65 connected"), 5000);
    QCOMPARE(controller.selectedMicrophone(), wave);
    QCOMPARE(controller.deviceNoticeAction(), QString("Use it"));
    shot(window, "S2-new-device-toast");
    QTest::keyClick(window, Qt::Key_U);
    QTRY_COMPARE(controller.selectedMicrophone(), QString("bluez_input.FA_KE_00_00_00_01"));
    QVERIFY(controller.deviceNoticeText().isEmpty());
    QVERIFY(!window->property("leaveConfirm").toBool());
    controller.leave();
    clearAudioPreferences();
  }
  // R: the Audio tab opens on devices; settings follow under one heading.
  void audioPaneDevicesFirst() {
    clearAudioPreferences();
    AppController controller(true);
    QQmlApplicationEngine engine;
    load(engine, controller);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTRY_VERIFY(!controller.microphones().isEmpty());
    window->contentItem()->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Comma);
    QTRY_VERIFY(findVisible(window->contentItem(), "paneDeviceList"));
    auto* devices = findVisible(window->contentItem(), "paneDeviceList");
    auto* heading = findVisible(window->contentItem(), "meetingSettingsHeading");
    auto* links = findVisible(window->contentItem(), "joinLinksImmediatelySetting");
    QVERIFY(heading && links);
    QVERIFY(devices->mapToScene(QPointF()).y() < heading->mapToScene(QPointF()).y());
    QVERIFY(heading->mapToScene(QPointF()).y() < links->mapToScene(QPointF()).y());
    // The list has focus on open, so digits pick directly.
    QTRY_VERIFY(devices->hasActiveFocus());
    shot(window, "R-audio-pane");
    QTest::keyClick(window, Qt::Key_2);
    QTRY_VERIFY(controller.selectedMicrophone().contains("OBSBOT"));
    clearAudioPreferences();
  }
 private:
  static QStringList rowNames(QQuickItem* root) {
    QStringList names;
    std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
      if (item->objectName() == "deviceName" && item->isVisible()) names << item->property("text").toString();
      for (auto* child : item->childItems()) walk(child);
    };
    walk(root);
    return names;
  }
  static int countVisible(QQuickItem* root, const QString& name) {
    int count = root->objectName() == name && root->isVisible();
    for (auto* child : root->childItems()) if (child->isVisible()) count += countVisible(child, name);
    return count;
  }
  // OMAROOM_TEST_SHOTS=<dir> saves offscreen review screenshots; no-op otherwise.
  static void shot(QQuickWindow* window, const char* name) {
    const auto dir = qEnvironmentVariable("OMAROOM_TEST_SHOTS");
    if (dir.isEmpty()) return;
    QTest::qWait(150);
    window->grabWindow().save(dir + "/" + name + ".png");
  }
  static void clearAudioPreferences() {
    QSettings settings(omaroom::settingsPath(), QSettings::IniFormat);
    settings.remove("audio");
    settings.sync();
  }
  static QQuickItem* findVisible(QQuickItem* item, const QString& name) {
    if (item->objectName() == name && item->isVisible()) return item;
    for (auto* child : item->childItems())
      if (auto* found = findVisible(child, name)) return found;
    return nullptr;
  }
  static void load(QQmlApplicationEngine& engine, AppController& controller,
                   const QString& initialInput = {}, bool autoJoin = false) {
    engine.rootContext()->setContextProperty("meetingController", &controller);
    engine.rootContext()->setContextProperty("autoJoinDemo", autoJoin);
    engine.rootContext()->setContextProperty("initialMeetingInput", initialInput);
    engine.load(QUrl::fromLocalFile(QStringLiteral(OMAROOM_UI_SOURCE) + "/Main.qml"));
    QCOMPARE(QGuiApplication::topLevelWindows().size(), 1);

  }
};
QTEST_MAIN(KeysTest)
#include "keys_test.moc"
