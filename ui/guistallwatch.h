#pragma once
#include <QFile>
#include <QString>
#include <atomic>
#include <algorithm>
#include <pthread.h>
#include <chrono>
#include <functional>
#include <map>
#include <thread>
#include <sys/syscall.h>
#include <unistd.h>

// Only atomics and /proc are read by the watchdog; never call into QML/GUI here.
// syscall arguments (addresses/data) are deliberately neither retained nor logged.
class GuiStallWatch final {
 public:
  using Clock = std::chrono::steady_clock;
  static qint64 now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
  }
  std::atomic<qint64> heartbeat{now()};
  std::atomic<bool> enabled{false};
  std::atomic<int> event{0};
 private:
  std::atomic<const char*>& activity_;
  std::function<void(const QString&)> log_;
  QString task_;
  std::jthread worker_;
  static QByteArray read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll().trimmed() : QByteArray{};
  }
  template<class K> static K dominant(const std::map<K,int>& counts, K fallback) {
    int best=0;
    for (const auto& [key,count]:counts) if (count>best) { best=count; fallback=key; }
    return fallback;
  }
  void run(std::stop_token stop) {
    int samples=0, running=0, futex=0, poll=0, ioctl=0, other=0, unavailable=0;
    qint64 beat=0, maxLate=0;
    int lastEvent=0;
    const char* lastActivity="startup";
    std::map<QByteArray,int> wchans, syscalls;
    auto finish=[&] {
      if (!samples) return;
      log_(QString("late_ms=%1 samples=%2 running=%3 futex=%4 poll_epoll=%5 ioctl=%6 other=%7 unavailable=%8 dominant_wchan=%9 dominant_syscall=%10 last_window_event=%11 last_gui_activity=%12")
        .arg(static_cast<double>(maxLate)/1e6,0,'f',2).arg(samples).arg(running).arg(futex).arg(poll).arg(ioctl).arg(other).arg(unavailable)
        .arg(QString::fromLatin1(dominant(wchans,QByteArray("unknown"))))
        .arg(QString::fromLatin1(dominant(syscalls,QByteArray("unknown"))))
        .arg(lastEvent).arg(lastActivity));
      samples=running=futex=poll=ioctl=other=unavailable=0; maxLate=0; wchans.clear(); syscalls.clear();
    };
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      const auto current=heartbeat.load();
      if (current!=beat || !enabled.load()) { finish(); beat=current; }
      const auto late=now()-current-20000000;
      if (!enabled.load() || late<=100000000) continue;
      maxLate=std::max(maxLate,late); ++samples;
      lastEvent=event.load(); lastActivity=activity_.load();
      const auto stat=read(task_+"stat");
      const auto state=stat.mid(stat.lastIndexOf(')')+2,1);
      auto wchan=read(task_+"wchan");
      if (wchan.isEmpty()) wchan="unknown";
      ++wchans[wchan];
      const auto raw=read(task_+"syscall");
      bool valid=false;
      const auto number=raw.split(' ').value(0);
      const auto call=number.toLongLong(&valid);
      ++syscalls[valid?number:raw=="running"?QByteArray("running"):QByteArray("unavailable")];
      if (state=="R" || raw=="running") ++running;
      else if (wchan.contains("futex") || (valid && call==SYS_futex)) ++futex;
      else if (wchan.contains("poll") || (valid && (call==SYS_poll || call==SYS_ppoll || call==SYS_epoll_wait || call==SYS_epoll_pwait))) ++poll;
      else if (valid && call==SYS_ioctl) ++ioctl; // ioctl alone does not prove GPU blocking.
      else if (stat.isEmpty() || (!valid && raw.isEmpty())) ++unavailable;
      else ++other;
    }
    finish();
  }
 public:
  GuiStallWatch(std::atomic<const char*>& activity, std::function<void(const QString&)> log)
    : activity_(activity), log_(std::move(log)), task_(QString("/proc/self/task/%1/").arg(::syscall(SYS_gettid))),
      worker_([this](std::stop_token stop) { pthread_setname_np(pthread_self(),"gui-watchdog"); run(stop); }) {}
  ~GuiStallWatch() { worker_.request_stop(); worker_.join(); }
};
