#pragma once
#include "appcontroller.h"
#include "cadence.h"
#include "memorytelemetry.h"
#include "guistallwatch.h"
#include <QQuickWindow>
#include <QTimer>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QUrl>
#include <QThread>
#include <mutex>
#include <unistd.h>

// Signal timing measures CPU scenegraph work and swap cadence, not GPU execution
// or compositor presentation. Direct connections preserve render-thread timing.
class Smoothness final : public QObject {
  AppController& controller_;
  QQuickWindow& window_;
  QElapsedTimer clock_;
  QTimer watchdog_, summary_, cpuTimer_;
  std::mutex mutex_;
  omaroom::Cadence swaps_, render_;
  qint64 lastSwap_=0, renderStart_=0, lastTick_=0, lastSummary_=0, lastCpu_=0;
  quint64 swapsCount_=0, syncCount_=0, renderCount_=0, busy_=0;
  int activity_=0;
  GuiStallWatch sampler_;
  QHash<QString,quint64> cpu_;
  omaroom::MemoryTelemetry memory_;
  static quint64 ticks(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return 0;
    const auto data=file.readAll();
    const auto fields=data.mid(data.lastIndexOf(')')+2).simplified().split(' ');
    return fields.size()>12?fields[11].toULongLong()+fields[12].toULongLong():0;
  }
  void cpu(qint64 now) {
    const double seconds=(now-lastCpu_)/1e9;
    QList<QPair<double,QString>> threads;
    QHash<QString,quint64> next;
    for (const auto& id:QDir("/proc/self/task").entryList(QDir::Dirs|QDir::NoDotAndDotDot)) {
      const auto value=ticks("/proc/self/task/"+id+"/stat"); next[id]=value;
      if (cpu_.contains(id) && value>=cpu_[id]) threads.append({100.0*(value-cpu_[id])/sysconf(_SC_CLK_TCK)/seconds,id});
    }
    const auto process=ticks("/proc/self/stat"); next["process"]=process;
    if (cpu_.contains("process")) {
      std::sort(threads.begin(),threads.end(),[](const auto& a,const auto& b){ return a.first>b.first; });
      QStringList top;
      QStringList names;
      for (int i=0;i<std::min(5,static_cast<int>(threads.size()));++i) {
        const auto id=threads[i].second;
        QFile comm("/proc/self/task/"+id+"/comm");
        QString name="unknown";
        if (comm.open(QIODevice::ReadOnly)) name=QString::fromUtf8(comm.readAll()).trimmed();
        // Percent encoding keeps spaces/comm punctuation inside one field.
        names << id+":"+QString::fromLatin1(QUrl::toPercentEncoding(name));
        top << QString("%1:%2").arg(id).arg(threads[i].first,0,'f',1);
      }
      controller_.logTelemetry("perf-cpu",QString("seconds=%1 process_pct=%2 top_tid_pct=%3 top_tid_name=%4")
        .arg(seconds,0,'f',3).arg(100.0*(process-cpu_["process"])/sysconf(_SC_CLK_TCK)/seconds,0,'f',1).arg(top.join(',')).arg(names.join(',')));
    }
    controller_.logTelemetry("perf-mem",QString::fromStdString(memory_.sample()));
    cpu_=next; lastCpu_=now;
  }
  bool eventFilter(QObject*, QEvent* event) override {
    sampler_.event.store(event->type());
    switch (event->type()) {
      case QEvent::MouseButtonPress: case QEvent::KeyPress: case QEvent::Resize:
      case QEvent::Move: case QEvent::UpdateRequest: activity_=event->type(); break;
      default: break;
    }
    return false;
  }
 public:
  Smoothness(QQuickWindow& window, AppController& controller):QObject(&window),controller_(controller),window_(window),
      sampler_(controller.guiActivityMarker(), [&controller](const QString& line) { controller.logTelemetry("gui-stall-sample",line); }) {
    clock_.start(); window.installEventFilter(this);
    connect(&window,&QQuickWindow::sceneGraphInvalidated,this,[this] { controller_.logTelemetry("scenegraph","invalidated"); },Qt::DirectConnection);
    connect(&window,&QQuickWindow::beforeSynchronizing,this,[this] {
      if (QThread::currentThread()==thread()) controller_.markGuiActivity("scenegraph-sync");
      std::lock_guard lock(mutex_); ++syncCount_;
    },Qt::DirectConnection);
    connect(&window,&QQuickWindow::beforeRendering,this,[this] {
      if (QThread::currentThread()==thread()) controller_.markGuiActivity("scenegraph-render-present");
      std::lock_guard lock(mutex_); renderStart_=clock_.nsecsElapsed(); ++renderCount_;
    },Qt::DirectConnection);
    connect(&window,&QQuickWindow::afterRendering,this,[this] {
      std::lock_guard lock(mutex_); render_.add((clock_.nsecsElapsed()-renderStart_)/1e6);
    },Qt::DirectConnection);
    connect(&window,&QQuickWindow::frameSwapped,this,[this] {
      std::lock_guard lock(mutex_); const auto now=clock_.nsecsElapsed();
      if (lastSwap_) swaps_.add((now-lastSwap_)/1e6);
      lastSwap_=now; ++swapsCount_;
      controller_.framesSwapped();
    },Qt::DirectConnection);
    watchdog_.setTimerType(Qt::PreciseTimer); watchdog_.setInterval(20);
    connect(&watchdog_,&QTimer::timeout,this,[this] {
      const auto now=clock_.nsecsElapsed();
      if (lastTick_ && controller_.inMeeting() && now-lastTick_>120000000)
        controller_.logTelemetry("gui-stall",QString("late_ms=%1 last_window_event=%2 last_gui_activity=%3").arg((now-lastTick_)/1e6-20,0,'f',2).arg(activity_).arg(controller_.lastGuiActivity()));
      sampler_.heartbeat.store(GuiStallWatch::now());
      sampler_.enabled.store(controller_.inMeeting());
      lastTick_=now;
    }); watchdog_.start();
    cpuTimer_.setInterval(10000);
    connect(&cpuTimer_,&QTimer::timeout,this,[this] { cpu(clock_.nsecsElapsed()); });
    connect(&controller_,&AppController::meetingStateChanged,this,[this] {
      if (controller_.inMeeting() && !cpuTimer_.isActive()) {
        cpu_.clear(); memory_.reset(); lastCpu_=clock_.nsecsElapsed(); cpu(lastCpu_); cpuTimer_.start();
      } else if (!controller_.inMeeting()) { cpuTimer_.stop(); cpu_.clear(); }
    });
    summary_.setInterval(5000);
    connect(&summary_,&QTimer::timeout,this,[this] {
      const auto now=clock_.nsecsElapsed(); const double seconds=(now-lastSummary_)/1e9; lastSummary_=now;
      QString line;
      {
        std::lock_guard lock(mutex_);
        line=QString("seconds=%1 rendered_fps=%2 frame_p50_ms=%3 frame_p95_ms=%4 frame_max_ms=%5 render_p50_ms=%6 render_p95_ms=%7 render_max_ms=%8 size=%9x%10")
          .arg(seconds,0,'f',3).arg(swapsCount_/seconds,0,'f',2)
          .arg(swaps_.percentile(.5),0,'f',2).arg(swaps_.percentile(.95),0,'f',2).arg(swaps_.maximum,0,'f',2)
          .arg(render_.percentile(.5),0,'f',2).arg(render_.percentile(.95),0,'f',2).arg(render_.maximum,0,'f',2)
          .arg(window_.width()).arg(window_.height());
        line+=QString(" sync_count=%1 render_count=%2 swap_age_ms=%3")
          .arg(syncCount_).arg(renderCount_).arg(lastSwap_?static_cast<double>(now-lastSwap_)/1e6:-1,0,'f',2);
        swaps_.clear(); render_.clear(); swapsCount_=syncCount_=renderCount_=0;
      }
      line+=QString(" qt_visible=%1 qt_exposed=%2 render_active=%3 suspended=%4")
        .arg(window_.isVisible()).arg(window_.isExposed())
        .arg(window_.property("renderActive").toBool()).arg(controller_.videoSuspended());
      const auto stats=controller_.frameStatistics();
      line+=QString(" busy_drops=%1 graphics_api=%2").arg(stats.droppedBusy-busy_).arg(window_.rendererInterface()->graphicsApi()); busy_=stats.droppedBusy;
      const auto streams=controller_.streamTelemetry(seconds);
      if (!controller_.inMeeting()) return;
      for (const auto& stream:streams) controller_.logTelemetry("perf-stream",stream);
      controller_.logTelemetry("perf-window",line);
    }); summary_.start();
  }
};
