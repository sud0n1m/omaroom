#pragma once
#include "productenv.h"
#include <QDateTime>
#include <QString>
#include <chrono>

namespace omaroom {
struct PhaseStamp {
  qint64 processMs;
  qint64 epochMs;
};
// Constructed at main entry, before Qt/platform/plugin initialization. Durations
// use steady_clock; a launch epoch only supplies the initial click-to-main gap.
class PhaseClock {
 public:
  static PhaseClock& instance() { static PhaseClock clock; return clock; }
  PhaseStamp now() const {
    return {std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start_).count(), QDateTime::currentMSecsSinceEpoch()};
  }
  void setLaunchEpoch(qint64 epoch) {
    if (epoch > 0 && epoch <= epoch_ && epoch_ - epoch < 300000) gap_ = epoch_ - epoch;
  }
  PhaseStamp start() const { return {0, epoch_}; }
  QString format(const QString& phase, PhaseStamp stamp) const {
    return QStringLiteral("process_ms=%1 launch_ms=%2 epoch_ms=%3 phase=%4")
        .arg(stamp.processMs).arg(stamp.processMs + gap_).arg(stamp.epochMs).arg(phase);
  }
 private:
  PhaseClock() { setLaunchEpoch(omaroom::environment("OMAROOM_LAUNCH_EPOCH_MS").toLongLong()); }
  std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
  qint64 epoch_ = QDateTime::currentMSecsSinceEpoch();
  qint64 gap_ = 0;
};
}
