#pragma once
#include <QObject>
#include <QQuickWindow>
#include <QLocalSocket>
#include <QTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QDBusVariant>
#include "appcontroller.h"
#include "activitypolicy.h"

class VideoIdle;

// Event-driven compositor visibility, plus logind's session idle hint.
class WindowActivity final : public QObject {
  Q_OBJECT
 public:
  WindowActivity(QQuickWindow* window, AppController* controller);
  ~WindowActivity() override;
 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
 private slots:
  void idleChanged(const QString& interface, const QVariantMap& changed, const QStringList& invalidated);
  void screenLocked(bool locked);
 private:
  void refresh();
  void configureIdle();
  void apply();
  void query(const QString& command, std::function<void(QByteArray)> done);
  VideoIdle* idleMonitor_=nullptr;
  unsigned idleSeconds_=~0U;
  QQuickWindow* window_;
  AppController* controller_;
  QLocalSocket events_;
  QTimer debounce_, reconnect_, hiddenTimer_;
  QElapsedTimer activityClock_;
  omaroom::HiddenDebounce hiddenDebounce_;
  QString socketPath_;
  QJsonArray clients_, monitors_;
  QJsonObject active_;
  QElapsedTimer resumeTime_, inputIdleTime_;
  QString hiddenReason_;
  QJsonObject covering_, own_;
  bool wasPaused_=false, awaitingFrame_=false;
  bool querying_=false, again_=false, idle_=false, locked_=false, confirmedLock_=false, inputIdle_=false;
};
