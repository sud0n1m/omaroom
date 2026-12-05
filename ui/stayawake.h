// Turns on Omarchy's "Stay awake" while a call is active, the same way
// omarchy-update-stay-awake does during system updates:
//  - Only if Stay awake is off. Omaroom then writes an owner token into
//    ~/.local/state/omarchy/indicators/stay-awake after running the stock
//    `omarchy-toggle-idle stay-awake`.
//  - On release it runs `omarchy-toggle-idle allow-idle` only if the file still
//    holds our token. A Stay awake the user set (empty file, or re-toggled via
//    the bar, which rewrites the file) is never undone.
//  - At startup a token left by a crashed Omaroom (dead pid) is released.
// Commands run on a private single-thread pool so the UI never waits.
#pragma once
#include <QString>
#include <QThreadPool>
#include <functional>

namespace omaroom {

class StayAwake {
 public:
  using Log = std::function<void(const QString&)>;
  explicit StayAwake(Log log, QString stateFile = {}, QString toggleCommand = {});
  ~StayAwake();
  void set(bool active);      // Asynchronous; ordered.
  void recoverStale();        // Asynchronous; call once at startup.
  void waitForIdle();         // Tests and shutdown.
  QString token() const { return token_; }

 private:
  void acquire();
  void release();
  bool runToggle(const char* arg);
  QString readState(bool* exists) const;
  Log log_;
  QString stateFile_, command_, token_;
  bool held_ = false;         // Worker-thread state.
  bool wanted_ = false;       // GUI-thread state.
  QThreadPool pool_;
};

}  // namespace omaroom
