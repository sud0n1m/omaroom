#pragma once

#include <QString>
#include <QSet>
#include "phaselog.h"

#include <mutex>
#include <deque>
#include <condition_variable>
#include <thread>

// Timestamped, append-only diagnostics log for live-run debugging, mirrored to
// stderr. The directory is 0700 and the file 0600; callers must never pass
// tokens, ZAKs or credentials. Thread-safe: SDK diagnostics arrive off the UI
// thread and are written as they arrive.
class EventLog final {
 public:
  // $XDG_STATE_HOME/omaroom/logs/omaroom-YYYYmmdd-HHMMSS.log.
  static QString defaultPath();

  EventLog() = default;
  ~EventLog();
  EventLog(const EventLog&) = delete;
  EventLog& operator=(const EventLog&) = delete;

  // Creates private session files, prunes after 30 days and updates latest.
  // Same-second runs get a numeric suffix. Explicit non-session paths append.
  // On failure returns false and keeps mirroring to stderr.
  bool open(const QString& path, QString* error = nullptr);
  void enableAsync();
  void flush();
  void write(const QString& category, const QString& text);
  void phase(const QString& name, omaroom::PhaseStamp stamp = omaroom::PhaseClock::instance().now());
  QString path() const { return path_; }

 private:
  void writeLine(const QByteArray& line);
  std::deque<QByteArray> lines_;
  std::condition_variable wake_, drained_;
  std::thread writer_;
  bool stopping_ = false, writing_ = false;
  size_t dropped_ = 0;
  std::mutex phaseMutex_;
  QSet<QString> phases_;
  std::mutex mutex_;
  int fd_ = -1;
  QString path_;
};
