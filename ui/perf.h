#pragma once
#include "productenv.h"
// Opt-in fake-only fixtures used by tools/perfstat.py. No real client actions.
#include <QQuickWindow>
#include <QTimer>
#include <QImage>

inline void configurePerfDemo(AppController& controller, QQmlApplicationEngine& engine) {
  if (omaroom::environmentIsSet("OMAROOM_GUI_STRESS")) {
    controller.setMediaSetting("pauseOccluded",0);
    controller.setMediaSetting("idleSeconds",0);
  }
  if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
    const auto size=omaroom::environment("OMAROOM_PERF_SIZE").split('x');
    if (size.size()==2 && size[0].toInt()>0 && size[1].toInt()>0) window->resize(size[0].toInt(),size[1].toInt());
    QObject::connect(window, &QQuickWindow::frameSwapped, window, [window, first = true]() mutable {
      if (first) {
        first = false;
        qInfo("PERF first-window-frame width=%d height=%d dpr=%.2f", window->width(), window->height(), window->devicePixelRatio());
      }
    });
  }
  if (omaroom::environment("OMAROOM_PERF_SCENARIO")==QStringLiteral("jitter")) {
    auto* churn=new QTimer(&engine);
    QObject::connect(churn,&QTimer::timeout,&engine,[&engine,step=0]() mutable {
      if (auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
        ++step;
        window->setProperty("galleryView",step%2==0);
        window->setProperty("rightPanelTab",1);
        window->setProperty("rightPanelOpen",step%3==0);
      }
    });
    churn->start(4000);
  }
  if (omaroom::environmentInt("OMAROOM_PERF_AUDIO_ONLY")==1) controller.setAudioOnly(true);
  if (omaroom::environment("OMAROOM_PERF_SCENARIO") == QStringLiteral("share"))
    QTimer::singleShot(1200, &controller, [&controller] { controller.toggleShare(); });
  if (omaroom::environmentIsSet("OMAROOM_PERF_CLIP") || omaroom::environmentIsSet("OMAROOM_PERF_SETTINGS"))
    QTimer::singleShot(1200, &engine, [&engine] {
      if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
        window->setProperty("rightPanelTab", 2);
        window->setProperty("rightPanelOpen", true);
      }
    });
  // Fake-only pause fixture: exercise the same controller + QML visibility path.
  if (omaroom::environmentInt("OMAROOM_PERF_PAUSE")==1) {
    QTimer::singleShot(1500,&engine,[&controller,&engine] {
      controller.setVideoSuspended(true,QStringLiteral("occluded-floating"));
      if (auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) window->setProperty("renderActive",false);
    });
    const int resume=omaroom::environmentInt("OMAROOM_PERF_RESUME_MS");
    if (resume>1500) QTimer::singleShot(resume,&engine,[&controller,&engine] {
      controller.setVideoSuspended(false);
      if (auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) window->setProperty("renderActive",true);
    });
  }
  const auto snapshot = omaroom::environment("OMAROOM_PERF_SNAPSHOT");
  if (!snapshot.isEmpty()) QTimer::singleShot(2500, &engine, [&engine, snapshot] {
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
    if (!window || !window->grabWindow().save(snapshot)) qFatal("Performance snapshot failed");
    QCoreApplication::quit();
  });
  const int duration = omaroom::environmentInt("OMAROOM_PERF_EXIT_MS");
  if (duration > 0) QTimer::singleShot(duration, &engine, &QCoreApplication::quit);
}
