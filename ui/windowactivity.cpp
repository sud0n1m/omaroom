#include "productenv.h"
#include "windowactivity.h"
#include "videoidle.h"
#include "activitypolicy.h"
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QEvent>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QQuickItem>
#include <utility>
#include <sys/socket.h>

WindowActivity::WindowActivity(QQuickWindow* window, AppController* controller)
    : QObject(window), window_(window), controller_(controller) {
  window_->installEventFilter(this);
  activityClock_.start();
  hiddenTimer_.setSingleShot(true);
  connect(&hiddenTimer_,&QTimer::timeout,this,[this] {
    if (events_.state()==QLocalSocket::ConnectedState) refresh();
    else apply();
  });
  connect(window_, &QQuickWindow::frameSwapped, this, [this] {
    if (awaitingFrame_) {
      awaitingFrame_=false;
      qInfo("video-activity first submitted frame after resume=%lld ms",resumeTime_.elapsed());
    }
  },Qt::QueuedConnection);
  connect(window_, &QWindow::visibleChanged, this, [this] { apply(); });
  connect(window_, &QWindow::windowStateChanged, this, [this] { apply(); });
  debounce_.setSingleShot(true);
  connect(&debounce_, &QTimer::timeout, this, &WindowActivity::refresh);
  const auto signature=qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
  if (!signature.isEmpty()) {
    socketPath_=qEnvironmentVariable("XDG_RUNTIME_DIR")+"/hypr/"+signature+"/";
    connect(&events_, &QLocalSocket::readyRead, this, [this] {
      while (events_.canReadLine()) {
        const auto line=events_.readLine();
        // Titles/audio meters don't change visibility. Avoid spawning queries per frame.
        if (line.startsWith("workspace") || line.startsWith("focusedmon") ||
            line.startsWith("movewindow") || line.startsWith("activewindowv2") ||
            line.startsWith("fullscreen") || line.startsWith("openwindow") ||
            line.startsWith("closewindow") || line.startsWith("monitor") ||
            line.startsWith("minimized") || line.startsWith("activespecial") ||
            line.startsWith("changefloatingmode") || line.startsWith("pin")) debounce_.start(0);
      }
    });
    connect(&events_, &QLocalSocket::connected, this, [this] { reconnect_.stop(); refresh(); });
    connect(&events_, &QLocalSocket::disconnected, this, [this] {
      hiddenReason_.clear(); covering_={}; apply(); reconnect_.start(2000);
    });
    connect(&events_, &QLocalSocket::errorOccurred, this, [this] { reconnect_.start(2000); });
    connect(&reconnect_, &QTimer::timeout, this, [this] {
      if (events_.state()==QLocalSocket::UnconnectedState) events_.connectToServer(socketPath_+".socket2.sock");
    });
    events_.connectToServer(socketPath_+".socket2.sock");
  }
  QDBusConnection::sessionBus().connect("", "/org/freedesktop/ScreenSaver",
      "org.freedesktop.ScreenSaver", "ActiveChanged", this, SLOT(screenLocked(bool)));
  // Async, so a missing logind service cannot delay window startup.
  auto bus=QDBusConnection::systemBus();
  auto message=QDBusMessage::createMethodCall("org.freedesktop.login1", "/org/freedesktop/login1",
                                            "org.freedesktop.login1.Manager", "GetSession");
  message << qEnvironmentVariable("XDG_SESSION_ID");
  auto* watcher=new QDBusPendingCallWatcher(bus.asyncCall(message),this);
  connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,bus](QDBusPendingCallWatcher* call) mutable {
    QDBusPendingReply<QDBusObjectPath> reply=*call; call->deleteLater();
    if (reply.isError()) return;
    const auto path=reply.value().path();
    bus.connect("org.freedesktop.login1",path,"org.freedesktop.DBus.Properties",
                "PropertiesChanged",this,SLOT(idleChanged(QString,QVariantMap,QStringList)));
    for (const QString& property : {QStringLiteral("IdleHint"),QStringLiteral("LockedHint")}) {
      auto get=QDBusMessage::createMethodCall("org.freedesktop.login1",path,"org.freedesktop.DBus.Properties","Get");
      get << "org.freedesktop.login1.Session" << property;
      auto* initial=new QDBusPendingCallWatcher(bus.asyncCall(get),this);
      connect(initial,&QDBusPendingCallWatcher::finished,this,[this,property](QDBusPendingCallWatcher* result) {
        QDBusPendingReply<QDBusVariant> value=*result; result->deleteLater();
        if (value.isError()) return;
        if (property=="LockedHint") confirmedLock_=value.value().variant().toBool();
        else idle_=value.value().variant().toBool();
        apply();
      });
    }
  });
  connect(controller_,&AppController::mediaSettingsChanged,this,[this] { configureIdle(); apply(); });
  connect(controller_,&AppController::meetingStateChanged,this,&WindowActivity::apply);
  connect(controller_,&AppController::sharingChanged,this,&WindowActivity::apply);
  configureIdle();
  apply();
}
void WindowActivity::configureIdle() {
  bool valid=false;
  const int overrideSeconds=omaroom::environmentInt("OMAROOM_VIDEO_IDLE_SECONDS",&valid);
  const unsigned seconds=valid && overrideSeconds>=0 && overrideSeconds<=86400?
      static_cast<unsigned>(overrideSeconds):controller_->mediaSettings().value("idleSeconds").toUInt();
  if (seconds==idleSeconds_) return;
  idleSeconds_=seconds; delete idleMonitor_; inputIdle_=false;
  idleMonitor_=new VideoIdle(this,seconds,[this](bool idle) { inputIdle_=idle; if (idle) inputIdleTime_.start(); else inputIdleTime_.invalidate(); apply(); });
}
WindowActivity::~WindowActivity() {
  window_->removeEventFilter(this);
  disconnect(window_,nullptr,this,nullptr);
  disconnect(&events_,nullptr,this,nullptr);
  for (auto* socket:findChildren<QLocalSocket*>()) socket->disconnect();
}
void WindowActivity::idleChanged(const QString& interface, const QVariantMap& changed, const QStringList&) {
  if (interface!="org.freedesktop.login1.Session") return;
  if (changed.contains("IdleHint")) idle_=changed["IdleHint"].toBool();
  if (changed.contains("LockedHint")) confirmedLock_=changed["LockedHint"].toBool();
  apply();
}
void WindowActivity::screenLocked(bool locked) { locked_=locked; apply(); }
bool WindowActivity::eventFilter(QObject* watched, QEvent* event) {
  if (watched==window_ && event->type()==QEvent::Expose) apply();
  return false;
}
void WindowActivity::query(const QString& command, std::function<void(QByteArray)> done) {
  auto* socket=new QLocalSocket(this);
  auto bytes=std::make_shared<QByteArray>();
  auto finished=std::make_shared<bool>(false);
  auto finish=[this,socket,bytes,finished,done] {
    controller_->markGuiActivity("window-activity-reply");
    if (std::exchange(*finished,true)) return;
    if (socket->isOpen()) *bytes+=socket->readAll();
    socket->abort(); socket->deleteLater(); done(*bytes);
  };
  connect(socket,&QLocalSocket::connected,socket,[socket,command] {
    socket->write(command.toUtf8()); socket->flush();
    // Hyprland processes IPC synchronously: send the request before Qt can
    // block on the compositor's next frame callback. Match hyprctl's half-close.
    ::shutdown(static_cast<int>(socket->socketDescriptor()),SHUT_WR);
  });
  connect(socket,&QLocalSocket::readyRead,socket,[socket,bytes,finish] {
    *bytes+=socket->readAll();
    if (!QJsonDocument::fromJson(*bytes).isNull()) finish();
  });
  connect(socket,&QLocalSocket::disconnected,socket,finish);
  connect(socket,&QLocalSocket::errorOccurred,socket,finish);
  QTimer::singleShot(150,socket,finish);
  socket->connectToServer(socketPath_+".socket.sock");
}
void WindowActivity::refresh() {
  if (querying_) { again_=true; return; }
  querying_=true;
  query("j/clients",[this](QByteArray bytes) {
    clients_=QJsonDocument::fromJson(bytes).array();
    query("j/monitors",[this](QByteArray monitors) {
      monitors_=QJsonDocument::fromJson(monitors).array();
      query("j/activewindow",[this](QByteArray active) {
        active_=QJsonDocument::fromJson(active).object();
        const auto verdict=omaroom::visibilityVerdict(clients_,monitors_,active_,QCoreApplication::applicationPid());
        hiddenReason_=verdict.reason; own_=verdict.own; covering_=verdict.covering;
        querying_=false; apply();
        if (std::exchange(again_,false)) debounce_.start(0);
      });
    });
  });
}
void WindowActivity::apply() {
  QString reason=hiddenReason_;
  if (!window_->isVisible()) reason="workspace-hidden";
  else if (window_->windowState()==Qt::WindowMinimized) reason="minimized";
  else if (!window_->isExposed() && reason.isEmpty()) reason="not-exposed";
  const bool pickerOpen=controller_->sharePickerOpen();
  if (pickerOpen || !controller_->mediaSettings().value("pauseOccluded").toBool()) reason.clear();
  const bool hidden=hiddenDebounce_.update(reason,covering_["address"].toString(),activityClock_.elapsed());
  if (!reason.isEmpty()) hiddenTimer_.start(250); else hiddenTimer_.stop();
  const QString idleReason=pickerOpen?QString():omaroom::idlePauseReason(controller_->inMeeting(),idleSeconds_!=0,inputIdle_,idle_,locked_,confirmedLock_);
  const bool paused=hidden || !idleReason.isEmpty();
  if (!idleReason.isEmpty()) reason=idleReason;
  if (wasPaused_ && !paused && controller_->inMeeting()) { resumeTime_.start(); awaitingFrame_=true; }
  if (paused) awaitingFrame_=false;
  wasPaused_=paused;
  const auto geometry=[](QRect r) { return QString("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()); };
  QString title=covering_["title"].toString().left(40);
  title.replace('\n',' '); title.replace('\r',' '); title.replace('"','\'');
  QString context=QString("lock_source=%6 cover_class=\"%1\" cover_title=\"%2\" cover_geometry=%3 our_geometry=%4 input_idle_s=%5")
    .arg(covering_["class"].toString(),title,geometry(omaroom::clientBounds(covering_)),geometry(own_.isEmpty()?window_->geometry():omaroom::clientBounds(own_)))
    .arg(inputIdleTime_.isValid()?qint64(idleSeconds_)+inputIdleTime_.elapsed()/1000:-1)
    .arg(confirmedLock_?"logind-LockedHint":"none");
  QStringList outputs;
  for (const auto& m:monitors_) {
    const auto o=m.toObject();
    outputs << QString("%1:%2:%3:%4").arg(o["id"].toInt()).arg(o["activeWorkspace"].toObject()["id"].toInt())
      .arg(o["specialWorkspace"].toObject()["id"].toInt()).arg(o["dpmsStatus"].toBool(true)?1:0);
  }
  context+=QString(" monitor=%1 workspace=%2 floating=%3 pinned=%4 qt_visible=%5 qt_exposed=%6 outputs_id_active_special_dpms=%7")
    .arg(own_["monitor"].toInt(-1)).arg(own_["workspace"].toObject()["id"].toInt())
    .arg(own_["floating"].toBool()).arg(own_["pinned"].toBool()).arg(window_->isVisible()).arg(window_->isExposed()).arg(outputs.join(','));
  controller_->setVideoSuspended(paused,reason,context);
  window_->setProperty("renderActive",!paused);
}
