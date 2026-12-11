#include "zc/video_budget.h"
#include "chatlinkifier.h"
#include "productenv.h"
#include "zc/video_resolution.h"
#include "appcontroller.h"
#include <QScreen>
#include <QQuickItem>
#include <cmath>
#include "crashlog.h"
#include "aicompanionstatus.h"
#include "meetinglink.h"
#include "linklaunch.h"
#include "audiodevices.h"
#include "startup.h"
#include <QClipboard>
#include <QThread>
#include <QQuickWindow>
#include "meetingcache.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include "zc/auth.h"

#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include "graphicsbackend.h"
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

#include <exception>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <tuple>
#include <utility>

// Off by default; QT_LOGGING_RULES="omaroom.ai.debug=true" traces AI Companion status changes.
Q_LOGGING_CATEGORY(lcAi, "omaroom.ai", QtWarningMsg)

namespace {

QString fromUtf8(const std::string& text) {
  return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

const QHash<QString,QList<int>>& mediaChoices() {
  static const QHash<QString,QList<int>> choices={
    {"sendResolution",{0,720,1080}}, {"sendFps",{0,10,15,24,30}},
    {"hd",{1,0}}, {"originalSound",{1,0}}, {"noise",{-1,0,1,2,3,4}},
    {"shareHardware",{-1,1,0}}, {"annotationHardware",{-1,1,0}},
    {"echo",{0,1,2,3}}, {"videoDenoise",{1,0}}, {"originalSize",{1,0}},
    {"receiveClass",{0,90,180,360,720,1080}}, {"pauseOccluded",{1,0}}, {"smoothPlayout",{1,0}},
    {"idleSeconds",{300,0,60,600}}, {"galleryTiles",{25,49,16,9}}, {"rawVideoMemory",{0,1}}, {"rawShareMemory",{0,1}}, {"rawAudioMemory",{0,1}}};
  return choices;
}

zc::MediaSettings mediaFromValues(const QVariantMap& values) {
  zc::MediaSettings settings;
  settings.send_resolution=values.value("sendResolution").toUInt();
  settings.send_fps=values.value("sendFps").toUInt();
  settings.raw_video_memory=values.value("rawVideoMemory").toUInt();
  settings.raw_share_memory=values.value("rawShareMemory").toUInt();
  settings.raw_audio_memory=values.value("rawAudioMemory").toUInt();
  settings.share_hardware=values.value("shareHardware").toInt();
  settings.annotation_hardware=values.value("annotationHardware").toInt();
  settings.hd=values.value("hd").toBool();
  settings.original_sound=values.value("originalSound").toBool();
  settings.noise=values.value("noise").toInt();
  settings.echo=values.value("echo").toInt();
  settings.video_denoise=values.value("videoDenoise").toBool();
  settings.original_size=values.value("originalSize").toBool();
  return settings;
}

// SDK data under ~/.zoomsdk/omaroom/, never the shared default ~/.zoomsdk/data.
constexpr const char* kSdkDataDir = "omaroom";

QString settingsPath() {
  return omaroom::settingsPath();
}

qint64 steadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Self view lamp thresholds. Cameras drop to 15 fps in low light, so only
// single digits read as slow.
constexpr int kSelfVideoSlowFps = 10;
constexpr qint64 kSelfVideoStallMs = 4000;
constexpr qint64 kSelfVideoStartMs = 8000;
// Half-octave area buckets: outline width changes when someone speaks must
// not reorder otherwise equal tiles in the receive budget.
uint64_t budgetArea(uint64_t area) {
  return area ? static_cast<uint64_t>(std::exp2(std::round(std::log2(static_cast<double>(area)) * 2) / 2)) : 0;
}

}  // namespace

AppController::AppController(bool useFake, QObject* parent, std::shared_ptr<zc::OAuthClient> oauth, bool deferBackgroundStartup, std::shared_ptr<AppStartup> startup)
    : QObject(parent), startup_(std::move(startup)),
      logOwner_(startup_ ? startup_->log : std::make_shared<EventLog>()), log_(*logOwner_), useFake_(useFake) {
  frames_.gapLogger=[this](zc::UserId user, zc::StreamKind kind, qint64 gap) {
    log_.write(QStringLiteral("frame-gap"),QStringLiteral("user=%1 kind=%2 gap_ms=%3")
      .arg(user).arg(kind==zc::StreamKind::Share?"share":"video").arg(gap));
  };
  applyFrameDemands();
  frameNotifyTimer_.setSingleShot(true);
  frameNotifyTimer_.setTimerType(Qt::PreciseTimer);
  connect(&frameNotifyTimer_,&QTimer::timeout,this,&AppController::presentTick);
  if (const auto fps=qEnvironmentVariable("OMAROOM_PRESENT_FPS"); !fps.isEmpty()) presentFps_=std::clamp(fps.toInt(),0,240);
  setDisplayRefreshRate(60);  // Until the window reports its screen.
  if (startup_) fileTasks_ = std::make_unique<FileTasks>();
  speakerPromoteTimer_.setSingleShot(true);
  speakerClock_.start();
  connect(&speakerPromoteTimer_, &QTimer::timeout, this, [this] {
    if (!budgetSpeaker_.promote(speakerClock_.elapsed())) return;
    log_.write(QStringLiteral("video-demand"), QStringLiteral("priority speaker=%1").arg(budgetSpeaker_.priority));
    demandBatchTimer_.start();
  });
  videoCapacityTimer_.setTimerType(Qt::PreciseTimer);  // coarse timers fire early
  videoCapacityTimer_.setInterval(static_cast<int>(zc::VideoCapacity::kGrowMs));
  connect(&videoCapacityTimer_, &QTimer::timeout, this, [this] {
    if (!videoCapacity_.grow(speakerClock_.elapsed())) return;
    log_.write(QStringLiteral("video-budget"), QStringLiteral("units=%1 reason=grow").arg(videoCapacity_.units));
    if (videoCapacity_.units>=zc::kVideoBudgetUnits) videoCapacityTimer_.stop();
    demandBatchTimer_.start();
  });
  subscriptionTimer_.setSingleShot(true);
  subscriptionTimer_.setInterval(250);
  connect(&subscriptionTimer_, &QTimer::timeout, this, &AppController::applyVideoDemands);
  demandBatchTimer_.setSingleShot(true);
  demandBatchTimer_.setInterval(0);
  connect(&demandBatchTimer_, &QTimer::timeout, this, [this] {
    markGuiActivity("video-demand-reconciliation");
    const auto wanted = desiredVideoClasses();
    // Off/on visibility must bypass the layout/class-change debounce.
    if (videoSubscriptions_.isEmpty() || wanted.isEmpty()) {
      subscriptionTimer_.stop(); pendingVideoSubscriptions_=wanted; applyVideoDemands(); return;
    }
    if (wanted == pendingVideoSubscriptions_ && wanted == videoSubscriptions_) return;
    pendingVideoSubscriptions_ = wanted;
    // Restart on every geometry batch, even if it stays in the same class.
    subscriptionTimer_.start();
  });
  oauth_ = std::move(oauth);
  selfVideoTimer_.setInterval(1000);
  connect(&selfVideoTimer_, &QTimer::timeout, this, &AppController::updateSelfVideo);
  connect(this, &AppController::videoOnChanged, this, &AppController::updateSelfVideo);
  levelTimer_.setInterval(100);
  levelTimer_.setTimerType(Qt::PreciseTimer);
  connect(&levelTimer_, &QTimer::timeout, this, [this] {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = audioLevelTimes_.begin(); it != audioLevelTimes_.end();) {
      if (now - it.value() > 350) {
        audioLevels_.remove(QString::number(it.key()));
        audioPeaks_.remove(QString::number(it.key()));
        it = audioLevelTimes_.erase(it);
        audioLevelsDirty_ = true;
      } else ++it;
    }
    if ((selfAudioLevel_ > 0 || selfAudioPeak_ > 0 || selfAudioClipping_) && now - selfAudioLevelTime_ > 350) {
      selfAudioLevel_ = 0; selfAudioPeak_ = 0; selfAudioClipping_ = false;
      audioLevelsDirty_ = true;
    }
    if (audioLevelsDirty_) {
      audioLevelsDirty_ = false;
      // While video is presenting, meters change on the same rendered frame
      // as video instead of adding an extra render between ticks.
      const bool presenting = presentPeriodNs_ > 0 && lastPresentTickNs_ >= 0 &&
          presentClockNs() - lastPresentTickNs_ < 4 * presentPeriodNs_;
      if (presenting) { levelsDeferred_ = true; schedulePresentation(); }
      else { markGuiActivity("audio-level-bindings"); emit audioLevelsChanged(); }
    }
    if (audioLevelTimes_.isEmpty() && selfAudioLevel_ == 0 && selfAudioPeak_ == 0 && !selfAudioClipping_)
      levelTimer_.stop();
  });
  auto* reconnectTimer = new QTimer(this);
  reconnectTimer->setInterval(1000);
  connect(reconnectTimer, &QTimer::timeout, this, [this] {
    if (state_ == zc::MeetingState::Reconnecting) emit meetingStateChanged();
  });
  reconnectTimer->start();
  auto* tokenTimer = new QTimer(this);
  tokenTimer->setInterval(30000);
  connect(tokenTimer, &QTimer::timeout, this, &AppController::maintainToken);
  tokenTimer->start();
  if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
    connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
      if (state == Qt::ApplicationActive) maintainToken();
    });
  connect(this, &AppController::meetingStateChanged, this, [this] { updateRoamPresence(); updateStayAwake(); });
  connect(this, &AppController::authChanged, this, [this] {
    if (authState_ != QStringLiteral("Waiting for browser")) identityLoading_ = false;
    if (authState_ == QStringLiteral("Signed in")) { tryLinkJoin(); refreshMeetings(); }
    else if (authState_ == QStringLiteral("Signed out")) {
      pendingLink_.clear();
      linkConnecting_ = false;
      emit meetingStateChanged();
      ++meetingsGeneration_;
      // An offline identity refresh must not discard the last successful list.
      meetingsBusy_ = false;
      emit meetingsChanged();
    }
    log_.write(QStringLiteral("auth"), authDetail_.isEmpty() ? authState_ : authState_ + QStringLiteral(": ") + authDetail_);
  });
  connect(this, &AppController::ownershipChanged, this, [this] {
    log_.write(QStringLiteral("owner"), ownershipMeetingId_ + QStringLiteral(": ") + meetingOwnership_);
  });
  if (startup_ && !startup_->loaded) {
    auto* poll = new QTimer(this);
    poll->setInterval(1);
    connect(poll, &QTimer::timeout, this, [this, poll, deferBackgroundStartup] {
      if (!startup_->loaded) return;
      poll->stop(); poll->deleteLater();
      finishStartup(deferBackgroundStartup);
    });
    poll->start();
  } else finishStartup(deferBackgroundStartup);
}

void AppController::finishStartup(bool deferBackgroundStartup) {
  QVariantMap settings;
  if (startup_) settings = startup_->settings;
  else {
    QSettings file(settingsPath(), QSettings::IniFormat);
    for (const auto& key : file.allKeys()) settings[key] = file.value(key);
  }
  for (auto it=mediaChoices().cbegin();it!=mediaChoices().cend();++it) {
    const int value=settings.value("media/"+it.key(),it.value().first()).toInt();
    mediaSettings_[it.key()]=it.value().contains(value)?value:it.value().first();
  }
  graphicsBackend_ = startupGraphicsBackend_ = omaroom::graphicsPreference(settings.value("media/graphicsBackend", "vulkan").toString());
  emit graphicsBackendChanged();
  joinLinksImmediately_ = settings.value(QStringLiteral("join/linksImmediately"), true).toBool();
  tellRoam_ = settings.value(QStringLiteral("presence/roam"), true).toBool();
  stayAwakeInCalls_ = settings.value(QStringLiteral("presence/stayAwake"), true).toBool();
  if (!useFake_) {
    stayAwake_ = std::make_unique<omaroom::StayAwake>([this](const QString& message) {
      QMetaObject::invokeMethod(this, [this, message] { log_.write(QStringLiteral("stay-awake"), message); }, Qt::QueuedConnection);
    });
    stayAwake_->recoverStale();
  }
  // Audio-only receive lasts one call and is never restored: a stray O once
  // left every later call without video (2026-12-01). Drop the key older
  // builds saved so it cannot linger in settings.ini.
  audioOnly_=false;
  if (settings.contains(QStringLiteral("media/audioOnly")))
    fileTask([path = settingsPath()] { QSettings(path, QSettings::IniFormat).remove(QStringLiteral("media/audioOnly")); });
  frames_.setEnabled(true);
  frames_.setSmoothPlayout(mediaSettings_.value("smoothPlayout",1).toBool());
  selfViewCollapsed_ = settings.value(QStringLiteral("video/selfViewCollapsed"), false).toBool();
  if (settings.value(QStringLiteral("video/gallerySelfView"), QStringLiteral("small")).toString() == QStringLiteral("equal"))
    gallerySelfView_ = QStringLiteral("equal");
  emit selfViewCollapsedChanged();
  emit gallerySelfViewChanged();
  const QString preview = settings.value(QStringLiteral("share/selfPreview"), QStringLiteral("thumbnail")).toString();
  if (preview == QStringLiteral("full") || preview == QStringLiteral("none")) selfSharePreview_ = preview;
  if (settings.value(QStringLiteral("share/filmstripPosition"), QStringLiteral("top")).toString() == QStringLiteral("bottom"))
    shareFilmstripPosition_ = QStringLiteral("bottom");
  autoAdmit_ = settings.value(QStringLiteral("waitingRoom/autoAdmit"), true).toBool();
  preferredMic_ = settings.value(QStringLiteral("audio/microphone")).toString();
  preferredMicName_ = settings.value(QStringLiteral("audio/microphoneName")).toString();
  preferredSpeaker_ = settings.value(QStringLiteral("audio/speaker")).toString();
  preferredSpeakerName_ = settings.value(QStringLiteral("audio/speakerName")).toString();
  QString logError;
  if (!startup_ && !log_.open(EventLog::defaultPath(), &logError)) {
    log_.write(QStringLiteral("log"), QStringLiteral("file log unavailable: ") + logError);
  }
  log_.phase(QStringLiteral("process start"), omaroom::PhaseClock::instance().start());
  if (!startup_) log_.write(QStringLiteral("app"),
             useFake_ ? QStringLiteral("Omaroom starting, fake backend")
                     : QStringLiteral("Omaroom starting, Zoom SDK backend, SDK data dir ~/.zoomsdk/") +
                           QString::fromLatin1(kSdkDataDir) + QLatin1Char('/'));
  log_.write(QStringLiteral("video-policy"),zc::receive_optimization()?
    QStringLiteral("optimized: tile classes + self preview + filtered upload + source cadence"):
    QStringLiteral("control: previous receive/render defaults"));
  if (qtCreated_.processMs >= 0) log_.phase(QStringLiteral("Qt app created"), qtCreated_);
  if (firstWindowFrame_.processMs >= 0) log_.phase(QStringLiteral("window first frame shown"), firstWindowFrame_);
  if (linkParsed_.processMs >= 0) log_.phase(QStringLiteral("URL parsed"), linkParsed_);
  try {
    if (startup_) {
      if (!startup_->error.isEmpty()) { setInlineError(startup_->error); return; }
      client_ = std::move(startup_->client);
      oauth_ = startup_->oauth;
      // Swap observers atomically: an unobserved gap could drop SDK Ready.
      // set_events drains old callbacks; new callbacks queue their GUI updates.
      if (client_) client_->set_events(this);
    } else if (useFake_) {
      client_ = zc::make_fake_client({omaroom::environment("OMAROOM_FAKE_SCENARIO").toStdString()});
    } else {
      const zc::SdkCredentials credentials = zc::load_credentials();
      zc::ZoomClientOptions options;
      options.sdk_data_dir = kSdkDataDir;
      client_ = zc::make_zoom_client(credentials, options);
      oauth_ = std::make_shared<zc::OAuthClient>(credentials);
    }
  } catch (const std::exception& exception) {
    setInlineError(fromUtf8(exception.what()));
    return;
  } catch (...) {
    setInlineError(QStringLiteral("Unable to initialize the meeting backend."));
    return;
  }
  if (client_) {
    if (startup_) {
      sdkReady_ = startup_->sdkReady;
      sdkStarting_ = !sdkReady_;
      // Apply the drained snapshot now, before any newer queued callbacks.
      state_ = startup_->state;
      stateDetail_ = fromUtf8(startup_->detail);
    } else client_->set_events(this);
    client_->set_frame_sink(this);
    applyMediaSettings();
    refreshAudioDevices();
    // Prepare devices and the mute-independent input monitor without joining.
    // AppStartup already pushed the saved devices before its initialize_audio.
    if (!startup_) { applyAudioPreferences(*client_, settings); client_->initialize_audio(); }
    startupFinished_ = true;
    emit mediaSettingsChanged(); emit audioOnlyChanged(); emit joinLinksImmediatelyChanged(); emit tellRoamChanged(); emit stayAwakeInCallsChanged(); emit meetingStateChanged();
    if (!joinLinksImmediately_) { pendingLink_.clear(); linkConnecting_ = false; emit meetingStateChanged(); }
    if (oauth_) identityLoading_ = true;
    if (!deferBackgroundStartup || backgroundRequested_ || linkLaunch_) QTimer::singleShot(0, this, &AppController::startBackgroundServices);
  } else {
    setInlineError(QStringLiteral(
        "Zoom SDK backend is unavailable. Add the SDK or launch with --fake."));
  }
}

void AppController::startBackgroundServices() {
  backgroundRequested_ = true;
  if (!startupFinished_) return;
  if (backgroundStarted_) return;
  backgroundStarted_ = true;
  if (!oauth_) {
    if (authState_ != QStringLiteral("Signed in")) { pendingLink_.clear(); linkConnecting_ = false; emit meetingStateChanged(); }
    else tryLinkJoin();
    return;
  }
  if (linkLaunch_) { refreshIdentity(false); return; }
  // Disk cache read/JSON parsing never delays the first window frame. Identity
  // and its ensuing meetings fetch start only after that cache attempt settles.
  const unsigned generation = meetingsGeneration_;
  auto result = std::make_shared<omaroom::MeetingCache>();
  auto* worker = QThread::create([result] { *result = omaroom::readMeetingCache(); });
  connect(worker, &QThread::finished, this, [this, result, generation] {
    if (generation != meetingsGeneration_) return;
    meetings_ = result->entries;
    personalMeetingId_ = result->pmi;
    personalMeetingUrl_ = result->personalUrl;
    emit meetingsChanged();
    refreshIdentity(false);
  }, Qt::QueuedConnection);
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start();
}

AppController::~AppController() {
  fileTasks_.reset();
  if (client_) {
    client_->set_frame_sink(nullptr);
    client_->set_events(nullptr);
  }
}

QString AppController::meetingState() const { return stateName(state_); }

uint AppController::shareUser() const {
  for (const QVariant& value : participants_) {
    const QVariantMap participant = value.toMap();
    if (participant.value(QStringLiteral("sharing")).toBool() &&
        !participant.value(QStringLiteral("self")).toBool()) {
      return participant.value(QStringLiteral("id")).toUInt();
    }
  }
  return 0;
}

void AppController::setDisplayRefreshRate(double hz) {
  if (!std::isfinite(hz) || hz < 20 || hz > 500) hz = 60;
  displayHz_ = hz;
  applyPresentationPeriod();
}

qint64 AppController::presentationPeriodFor(double sourceFps) const {
  // Tick no faster than the fastest visible source needs (all cameras at
  // 15 fps: 15 Hz), never faster than presentFps_, never slower than 10 Hz.
  const double rate = sourceFps > 0 ? std::clamp(sourceFps, 10.0, double(presentFps_)) : presentFps_;
  // Largest whole number of refreshes that keeps ticks at about that rate
  // or faster. 1% slack so 59.94 Hz still ticks every 2 refreshes (29.97 Hz).
  const int refreshes = std::max(1, static_cast<int>(std::floor(displayHz_ / rate + 0.01)));
  return static_cast<qint64>(std::llround(refreshes * 1e9 / displayHz_));
}

void AppController::applyPresentationPeriod() {
  if (presentFps_<=0) { presentPeriodNs_=0; frames_.setPresentationPeriod(0); return; }
  const auto period = presentationPeriodFor(sourceFps_);
  if (period == presentPeriodNs_) return;
  presentPeriodNs_ = period;
  frames_.setPresentationPeriod(presentPeriodNs_ / 1e6);
}

// Once a second: follow the visible streams' actual frame rate. Speed up at
// once (never show fewer frames than arrive); slow down only after two
// consecutive readings agree, so one quiet second does not flip the grid.
void AppController::updateSourceRate() {
  const qint64 now = presentClockNs();
  if (lastRateCheckNs_ >= 0 && now - lastRateCheckNs_ < 1000000000) return;
  lastRateCheckNs_ = now;
  const double fps = frames_.maxSourceFps(frameTargets_.uniqueKeys());
  if (fps <= 0 || presentFps_ <= 0) return;
  const auto candidate = presentationPeriodFor(fps);
  if (candidate == presentPeriodNs_) { slowerVotes_ = 0; sourceFps_ = fps; return; }
  if (candidate > presentPeriodNs_ && ++slowerVotes_ < 2) return;  // slow down on the second vote
  slowerVotes_ = 0;
  sourceFps_ = fps;
  applyPresentationPeriod();
  log_.write(QStringLiteral("video-present"), QStringLiteral("period_ms=%1 source_fps=%2").arg(presentPeriodNs_ / 1e6, 0, 'f', 2).arg(fps, 0, 'f', 1));
}

int AppController::presentationDelayMs() {
  const qint64 now = presentClockNs();
  if (presentPeriodNs_ <= 0) {  // Legacy: at most one batch per ~60 Hz frame.
    return static_cast<int>(std::max<qint64>(0, 16 - (now - std::max<qint64>(lastPresentTickNs_, 0)) / 1000000));
  }
  // After an idle gap, restart the grid half a tick after the frame that
  // woke it. Anchoring on the arrival itself would put that stream (and any
  // in phase with it) exactly on the tick boundary, where jitter flips its
  // frames between ticks.
  if (presentEpochNs_ < 0 || lastPresentTickNs_ < 0 || now - lastPresentTickNs_ > 4 * presentPeriodNs_) {
    presentEpochNs_ = now + presentPeriodNs_ / 2;
    return static_cast<int>((presentPeriodNs_ / 2 + 999999) / 1000000);
  }
  const qint64 next = presentEpochNs_ + ((now - presentEpochNs_) / presentPeriodNs_ + 1) * presentPeriodNs_;
  return static_cast<int>((next - now + 999999) / 1000000);
}

void AppController::schedulePresentation() {
  if (!frameNotifyTimer_.isActive()) frameNotifyTimer_.start(presentationDelayMs());
}

void AppController::presentLater(zc::UserId user, zc::StreamKind kind) {
  if (videoSuspended_ || audioOnly_) return;
  pendingFrameSignals_.insert(FrameHub::key(user, kind));
  schedulePresentation();
}

void AppController::dispatchFrame(quint64 key) {
  emit frameReady(static_cast<uint>(key >> 8U), static_cast<int>(key & 255U));
  for (auto it = frameTargets_.constFind(key); it != frameTargets_.cend() && it.key() == key; ++it)
    if (auto* item = qobject_cast<QQuickItem*>(it.value())) item->update();
}

void AppController::presentTick() {
  markGuiActivity("playout-presentation");
  lastPresentTickNs_ = presentClockNs();
  QSet<quint64> keys = std::exchange(pendingFrameSignals_, {});
  for (const auto key : frames_.takeArrivals()) keys.insert(key);
  if (!videoSuspended_ && !audioOnly_)
    for (const auto key : keys) dispatchFrame(key);
  if (!keys.isEmpty()) updateSourceRate();
  if (std::exchange(levelsDeferred_, false)) { markGuiActivity("audio-level-bindings"); emit audioLevelsChanged(); }
}

void AppController::watchVideoWindow(QQuickWindow* window) {
  if (!window || videoWindows_.contains(window)) return;
  videoWindows_.insert(window);
  if (auto* screen = window->screen()) setDisplayRefreshRate(screen->refreshRate());
  connect(window, &QWindow::screenChanged, this, [this](QScreen* screen) {
    if (screen) setDisplayRefreshRate(screen->refreshRate());
  });
  connect(window, &QObject::destroyed, this, [this, window] { videoWindows_.remove(window); });
  // Pump: after each swap, streams whose queued frame was not yet due are
  // woken again on the next tick (one pass, not one callback per item).
  connect(window, &QQuickWindow::frameSwapped, this, [this] {
    if (videoSuspended_ || audioOnly_ || frameTargets_.isEmpty()) return;
    const auto keys = frames_.pendingAmong(frameTargets_.uniqueKeys());
    if (keys.isEmpty()) return;
    for (const auto key : keys) pendingFrameSignals_.insert(key);
    if (presentPeriodNs_ > 0) schedulePresentation();
    else { presentTick(); for (auto* w : std::as_const(videoWindows_)) w->update(); }
  }, Qt::QueuedConnection);
}

bool AppController::takeFrame(zc::UserId user, zc::StreamKind kind,
                              quint64 after, VideoFrame* frame, bool* missing) const {
  return frames_.latest(user, kind, after, frame, missing);
}

void AppController::setGraphicsBackend(const QString& value) {
  if (omaroom::graphicsPreference(value) != value || value == graphicsBackend_) return;
  graphicsBackend_ = value;
  saveSetting("media/graphicsBackend", value);
  emit graphicsBackendChanged();
}

void AppController::applyMediaSettings() {
  if (!client_) return;
  client_->set_media_settings(mediaFromValues(mediaSettings_));
}
void AppController::setMediaSetting(const QString& key, int value) {
  if (!mediaChoices().contains(key) || !mediaChoices().value(key).contains(value) || mediaSettings_.value(key).toInt()==value) return;
  mediaSettings_[key]=value;
  saveSetting("media/"+key, value);
  log_.write(QStringLiteral("media-settings"),key+"="+QString::number(value));
  if (key=="smoothPlayout") { frames_.setSmoothPlayout(value!=0); emit framesReset(); }
  else if (key=="receiveClass") { subscriptionTimer_.stop(); applyVideoDemands(); }
  else if (key!="pauseOccluded" && key!="idleSeconds" && key!="galleryTiles") applyMediaSettings();
  emit mediaSettingsChanged();
}

void AppController::setAudioOnly(bool enabled) {
  if (audioOnly_.exchange(enabled)==enabled) return;
  frames_.setEnabled(!enabled && !videoSuspended_);
  subscriptionTimer_.stop(); applyVideoDemands(); applyShareDemands();
  emit framesReset(); emit audioOnlyChanged();
  log_.write(QStringLiteral("audio-only"),enabled?QStringLiteral("receive video off; audio and sending unchanged"):QStringLiteral("receive video on"));
}

void AppController::setVideoSuspended(bool suspended, const QString& reason, const QString& context) {
  if (sharePickerOpen()) suspended=false;
  if (videoSuspended_.exchange(suspended)==suspended) return;
  if (suspended) { pauseClock_.start(); pauseReason_=reason; }
  log_.write(QStringLiteral("video-activity"), suspended?
      QStringLiteral("suspended reason=%1 %2").arg(reason,context):
      QStringLiteral("resumed reason=%1 pause_ms=%2 %3").arg(pauseReason_).arg(pauseClock_.isValid()?pauseClock_.elapsed():0).arg(context));
  subscriptionTimer_.stop();
  frames_.setEnabled(!suspended && !audioOnly_);
  if (suspended) {
    frameNotifyTimer_.stop(); pendingFrameSignals_.clear();
    emit framesReset();
  } else {
    // Restart the presentation grid on the next frame. (Never invalidate
    // frameNotifyClock_: it is the clock's time base, and an invalid
    // QElapsedTimer makes every later timestamp meaningless.)
    lastPresentTickNs_ = presentEpochNs_ = lastRateCheckNs_ = -1;
    for (auto id:videoSubscriptions_.keys()) frames_.expect(id==selfId_.load()?0:id,
        id==selfId_.load()?zc::StreamKind::Preview:zc::StreamKind::Video);
    for (auto id:shareSubscriptions_) frames_.expect(id,zc::StreamKind::Share);
    // QML restores tile visibility in this turn. Reconcile after it has done so.
    demandBatchTimer_.start(); applyShareDemands();
  }
}

void AppController::applyShareDemands() {
  if (!client_ || (videoSuspended_ && !audioOnly_)) return;
  QSet<zc::UserId> wanted;
  if (inMeeting() && !videoSuspended_ && !audioOnly_) for (const auto& value:participants_) {
    const auto participant=value.toMap();
    if (participant.value("sharing").toBool() && !participant.value("self").toBool())
      wanted.insert(participant.value("id").toUInt());
  }
  for (auto id:shareSubscriptions_-wanted) client_->unsubscribe_share(id);
  for (auto id:wanted-shareSubscriptions_) {
    frames_.expect(id,zc::StreamKind::Share);
    client_->subscribe_share(id);
  }
  shareSubscriptions_=wanted;
}

void AppController::setFrameDemand(QObject* owner, uint user, int kind, const QSize& pixels) {
  frameDemands_[owner]={FrameHub::key(user,static_cast<zc::StreamKind>(kind)),pixels};
  applyFrameDemands();
}
void AppController::removeFrameDemand(QObject* owner) {
  if (frameDemands_.remove(owner)) applyFrameDemands();
}
void AppController::applyFrameDemands() {
  QHash<quint64,QSize> targets;
  frameTargets_.clear();
  for (auto it=frameDemands_.cbegin();it!=frameDemands_.cend();++it) frameTargets_.insert(it->key,it.key());
  for (const auto& demand:frameDemands_) {
    auto& size=targets[demand.key];
    size=size.expandedTo(demand.pixels);
  }
  frames_.setPresentationTargets(targets,zc::receive_optimization());
}

void AppController::setVideoDemand(QObject* owner, uint user, const QSize& pixels, bool largeSelf) {
  if (pixels.isEmpty()) { removeVideoDemand(owner); return; }
  const auto old = videoDemands_.constFind(owner);
  if (old != videoDemands_.cend() && old->user == user && old->pixels == pixels && old->largeSelf == largeSelf) return;
  videoDemands_.insert(owner, {user, pixels, largeSelf});
  demandBatchTimer_.start();
}

void AppController::removeVideoDemand(QObject* owner) {
  if (videoDemands_.remove(owner)) demandBatchTimer_.start();
}

QHash<zc::UserId, uint32_t> AppController::desiredVideoClasses() const {
  QHash<zc::UserId, uint32_t> wanted;
  if (!inMeeting() || audioOnly_) return wanted;
  if (videoSuspended_) return videoSubscriptions_;
  for (const auto& demand : videoDemands_) {
    const auto id = demand.user ? demand.user : selfId_.load();
    for (const auto& entry : participants_) {
      const auto participant = entry.toMap();
      if (participant.value(QStringLiteral("id")).toUInt() != id ||
          !participant.value(QStringLiteral("videoOn")).toBool()) continue;
      const auto resolution = mediaSettings_.value("receiveClass").toUInt()?mediaSettings_.value("receiveClass").toUInt():(zc::receive_optimization()?zc::tile_video_resolution(static_cast<uint32_t>(demand.pixels.width()),
          static_cast<uint32_t>(demand.pixels.height()),videoSubscriptions_.value(id)):
          zc::legacy_video_resolution(static_cast<uint32_t>(demand.pixels.width()),static_cast<uint32_t>(demand.pixels.height())));
      wanted[id] = std::max(wanted.value(id), resolution);
    }
  }
  std::vector<zc::VideoBudgetTile> remote;
  for (auto it=wanted.cbegin();it!=wanted.cend();++it) {
    if (it.key()==selfId_.load()) continue;
    uint64_t area=0;
    for (const auto& demand:videoDemands_)
      if (demand.user==it.key()) area=std::max(area,uint64_t(demand.pixels.width())*uint64_t(demand.pixels.height()));
    remote.push_back({it.key(),it.value(),budgetArea(area),it.key()==budgetSpeaker_.priority});
  }
  for (const auto& tile:zc::allocate_video_budget(std::move(remote),videoCapacity_.units)) wanted[tile.id]=tile.requested;
  return wanted;
}

void AppController::applyVideoDemands() {
  markGuiActivity("video-demand-apply");
  if (!client_ || !inMeeting() || (videoSuspended_ && !audioOnly_)) return;
  const auto wanted = desiredVideoClasses();
  bool largeSelf=false;
  for (const auto& demand:videoDemands_) largeSelf |= demand.largeSelf && !videoSuspended_ && !audioOnly_;
  client_->set_self_video_large(largeSelf);
  for (auto id : videoSubscriptions_.keys())
    if (!wanted.contains(id)) {
      client_->unsubscribe_video(id);
      log_.write(QStringLiteral("video-demand"), QStringLiteral("user=%1 off").arg(id));
    }
  for (const bool downgrade : {true, false})
  for (auto it = wanted.cbegin(); it != wanted.cend(); ++it)
    if (videoSubscriptions_.value(it.key()) != it.value() &&
        (it.value() < videoSubscriptions_.value(it.key())) == downgrade) {
      frames_.expect(it.key()==selfId_.load()?0:it.key(),
          it.key()==selfId_.load()?zc::StreamKind::Preview:zc::StreamKind::Video);
      client_->subscribe_video(it.key(), it.value() * 16 / 9, it.value());
      QSize pixels;
      for (const auto& demand:videoDemands_)
        if ((demand.user?demand.user:selfId_.load())==it.key()) pixels=pixels.expandedTo(demand.pixels);
      log_.write(QStringLiteral("video-demand"),QStringLiteral("user=%1 class=%2p tile-device-pixels=%3x%4")
        .arg(it.key()).arg(it.value()).arg(pixels.width()).arg(pixels.height()));
    }
  videoSubscriptions_ = wanted;
}

void AppController::join(const QString& meetingNumber, const QString& passcode,
                         const QString& displayName, bool startMuted,
                         bool startVideoOff) {
  if (!client_) {
    setInlineError(QStringLiteral("No meeting backend is available."));
    return;
  }
  if ((state_ == zc::MeetingState::Connecting && !linkConnecting_) || routePending_ || state_ == zc::MeetingState::Leaving || inMeeting() || creatingMeeting_) return;
  const QVariantMap parsed = parsedMeetingInput(meetingNumber);
  if (!parsed.value(QStringLiteral("valid")).toBool()) {
    setInlineError(QStringLiteral("Enter a meeting ID or a valid Zoom meeting link."));
    return;
  }
  if (meetingNumber.contains("://")) log_.phase(QStringLiteral("URL parsed"));
  const QString parsedPasscode = parsed.value(QStringLiteral("passcode")).toString();
  zc::JoinParams parameters;
  parameters.meeting_number =
      parsed.value(QStringLiteral("meetingId")).toString().toStdString();
  parameters.passcode =
      (passcode.isEmpty() ? parsedPasscode : passcode).toStdString();
  parameters.display_name = displayName.toStdString();
  parameters.start_muted = startMuted;
  parameters.start_video_off = startVideoOff;
  const QString meetingId = parsed.value(QStringLiteral("meetingId")).toString();
  joinBrowserUrl_ = omaroom::browserJoinLink(meetingId, parsedPasscode);
  setBrowserJoinUrl({});
  ++meetingsGeneration_;
  meetingsBusy_ = false;
  emit meetingsChanged();
  meetingEventsEnabled_ = true;
  framesEnabled_ = true;
  client_->set_frame_sink(this);
  micMuted_ = startMuted;
  videoOn_ = false;
  emit micMutedChanged();
  emit videoOnChanged();
  joinParams_ = parameters;
  meetingJoinUrl_ = meetingNumber;
  meetingPasscode_ = fromUtf8(parameters.passcode);
  emit meetingLinkChanged();
  waitingRoom_.clear();
  localIsHost_ = false;
  client_->set_auto_admit(false);
  emit waitingRoomChanged();
  ownerRetried_ = false;
  reachedMeeting_ = false;
  initialMediaPending_ = true;
  audioConnected_ = false;
  selfRole_.clear();
  const unsigned generation = ++joinGeneration_;
  const bool newlyCreated = !createdMeetingId_.isEmpty() && createdMeetingId_ == meetingId;
  createdMeetingId_.clear();

  if (authState_ != QStringLiteral("Signed in")) {
    log_.write(QStringLiteral("join"), meetingId + QStringLiteral(": not signed in"));
    enterMeeting(zc::JoinRoute::Join, {});
    return;
  }
  if (useFake_ && !oauth_) {
    log_.phase(QStringLiteral("ownership known"));
    log_.phase(QStringLiteral("fresh ZAK fetched"));
    // The fake has no Meetings API; an owned synthetic meeting is not running yet.
    enterMeeting(zc::choose_join_route(meetingOwned_ && ownershipMeetingId_ == meetingId, "waiting"),
                 "synthetic-zak");
    return;
  }

  // Same as zc-spike --host: read ownership and status from the Meetings API,
  // then fetch a ZAK (five-minute expiry) immediately before Start/Join.
  state_ = zc::MeetingState::Connecting;
  stateDetail_ = QStringLiteral("Checking the meeting host");
  emit meetingStateChanged();
  const std::shared_ptr<zc::OAuthClient> oauth = oauth_;
  QPointer<AppController> guarded(this);
  std::thread([oauth, guarded, generation, meetingId, newlyCreated] {
    QString note;
    zc::JoinRoute route = zc::JoinRoute::Join;
    std::string zak;
    QString zakError, joinUrl, meetingPasscode;
    try {
      if (newlyCreated) {
        // Creation already proves ownership; avoid an eventually-consistent
        // lookup accidentally downgrading this explicit Start to a guest Join.
        route = zc::JoinRoute::StartAsHost;
        note = QStringLiteral("Instant meeting created by this account");
      } else {
        const zc::OAuthMeeting meeting = oauth->get_meeting(meetingId.toStdString());
        joinUrl = fromUtf8(meeting.join_url);
        meetingPasscode = fromUtf8(meeting.passcode);
        route = zc::choose_join_route(meeting.owned, meeting.status);
        note = QStringLiteral("Meetings API owned=") + (meeting.owned ? QStringLiteral("true") : QStringLiteral("false")) +
               QStringLiteral(" status=") + (meeting.status.empty() ? QStringLiteral("(absent)") : fromUtf8(meeting.status));
      }
    } catch (const std::exception& exception) {
      note = QStringLiteral("Meetings API unavailable, treating as not owned: ") + fromUtf8(exception.what());
    }
    const auto ownershipStamp = omaroom::PhaseClock::instance().now();
    try {
      zak = oauth->get_zak();
      if (zak.empty()) {
        zakError = QStringLiteral("OAuth returned an empty ZAK");
      }
    } catch (const std::exception& exception) {
      zakError = fromUtf8(exception.what());
    }
    const auto zakStamp = omaroom::PhaseClock::instance().now();
    // Not hosting: ask for a local-recording join token so raw video works
    // without a live host prompt where the account allows it. Any failure
    // (scope not granted, local recording off) keeps today's request flow.
    std::string recordingToken;
    QString recordingNote;
    if (route == zc::JoinRoute::Join) {
      try {
        recordingToken = oauth->get_local_recording_token(meetingId.toStdString());
        recordingNote = recordingToken.empty() ? QStringLiteral("empty response") : QStringLiteral("received (value withheld)");
      } catch (const std::exception& exception) {
        recordingNote = QStringLiteral("unavailable: ") + fromUtf8(exception.what());
      }
    }
    QMetaObject::invokeMethod(
        guarded.data(),
        [guarded, generation, meetingId, note, route, zak, zakError, joinUrl, meetingPasscode, ownershipStamp, zakStamp, recordingToken, recordingNote] {
          if (!guarded || generation != guarded->joinGeneration_) {
            return;
          }
          guarded->log_.phase(QStringLiteral("ownership known"), ownershipStamp);
          if (!zak.empty() && zakError.isEmpty()) guarded->log_.phase(QStringLiteral("fresh ZAK fetched"), zakStamp);
          guarded->log_.write(QStringLiteral("join"), meetingId + QStringLiteral(": ") + note);
          if (!recordingNote.isEmpty())
            guarded->log_.write(QStringLiteral("join"), QStringLiteral("local-recording join token ") + recordingNote);
          guarded->joinParams_.app_privilege_token = recordingToken;
          if (!zakError.isEmpty()) {
            if (route != zc::JoinRoute::Join) {
              guarded->setInlineError(QStringLiteral("Could not fetch a fresh ZAK: ") + zakError);
              return;
            }
            guarded->log_.write(QStringLiteral("join"),
                QStringLiteral("Could not fetch a fresh ZAK; falling back to plain join: ") + zakError);
          }
          if (!joinUrl.isEmpty()) guarded->meetingJoinUrl_ = joinUrl;
          if (!meetingPasscode.isEmpty() && guarded->joinParams_.passcode.empty()) {
            guarded->meetingPasscode_ = meetingPasscode;
            guarded->joinParams_.passcode = meetingPasscode.toStdString();
          }
          emit guarded->meetingLinkChanged();
          guarded->enterMeeting(route, zak);
        },
        Qt::QueuedConnection);
  }).detach();
}

void AppController::enterMeeting(zc::JoinRoute route, const std::string& zak) {
  if (sdkStarting_) {
    routePending_ = true;
    pendingRoute_ = route;
    pendingZak_ = zak;
    state_ = zc::MeetingState::Connecting;
    stateDetail_ = QStringLiteral("Waiting for SDK authentication");
    emit meetingStateChanged();
    return;
  }
  routePending_ = false;
  pendingZak_.clear();
  joinRoute_ = route;
  retryRoute_ = route;
  retryParams_ = joinParams_;
  retryParams_.zak.clear();
  retryParams_.app_privilege_token.clear();  // Valid for 120 s; never reused.
  action_ = zc::MeetingAction::Wait;
  zc::JoinParams parameters = joinParams_;
  joinParams_.app_privilege_token.clear();
  QString line = QStringLiteral("route ") + QString::fromLatin1(zc::join_route_name(route));
  if (route == zc::JoinRoute::Join && !zak.empty()) {
    line += QStringLiteral(", authenticated (ZAK length=") + QString::number(zak.size()) + QStringLiteral(")");
  } else if (route != zc::JoinRoute::Join) {
    line += QStringLiteral(", fresh ZAK length=") + QString::number(zak.size()) +
            QStringLiteral(" (value withheld), native SDK authentication");
  }
  if (!parameters.app_privilege_token.empty()) line += QStringLiteral(", local-recording join token (value withheld)");
  if (!zak.empty() && !signedInName_.isEmpty()) parameters.display_name = signedInName_.toStdString();
  log_.write(QStringLiteral("join"), line);
  meetingSubmitted_ = true;
  switch (route) {
    case zc::JoinRoute::StartAsHost:
      parameters.zak = zak;
      parameters.meeting_owned = true;
      client_->start_meeting(parameters);
      break;
    case zc::JoinRoute::JoinAsOwner:
      parameters.zak = zak;
      parameters.meeting_owned = true;
      client_->join(parameters);
      break;
    case zc::JoinRoute::Join:
      parameters.zak = zak;
      parameters.meeting_owned = false;
      client_->join(parameters);
      break;
  }
}

void AppController::retryAsOwnerJoin(const QString& failure) {
  ownerRetried_ = true;
  log_.write(QStringLiteral("join"), QStringLiteral("Start failed before InMeeting (") + failure +
                                         QStringLiteral("); retrying once as owner join"));
  state_ = zc::MeetingState::Connecting;
  stateDetail_ = QStringLiteral("Start failed; joining as the owner");
  emit meetingStateChanged();
  if (useFake_) {
    enterMeeting(zc::JoinRoute::JoinAsOwner, "synthetic-zak");
    return;
  }
  const std::shared_ptr<zc::OAuthClient> oauth = oauth_;
  const unsigned generation = joinGeneration_;
  QPointer<AppController> guarded(this);
  std::thread([oauth, guarded, generation] {
    std::string zak;
    QString zakError;
    try {
      zak = oauth->get_zak();
      if (zak.empty()) {
        zakError = QStringLiteral("OAuth returned an empty ZAK");
      }
    } catch (const std::exception& exception) {
      zakError = fromUtf8(exception.what());
    }
    QMetaObject::invokeMethod(
        guarded.data(),
        [guarded, generation, zak, zakError] {
          if (!guarded || generation != guarded->joinGeneration_) {
            return;
          }
          if (!zakError.isEmpty()) {
            guarded->setInlineError(QStringLiteral("Could not fetch a fresh ZAK: ") + zakError);
            return;
          }
          guarded->enterMeeting(zc::JoinRoute::JoinAsOwner, zak);
        },
        Qt::QueuedConnection);
  }).detach();
}

void AppController::resetMeeting() {
  txSample_={}; txWarning_=false; txDismissed_=false; emit audioTxChanged();
  pendingLink_.clear(); linkConnecting_ = false;
  meetingNotice_.clear();
  routePending_ = false; pendingZak_.clear();
  meetingSubmitted_ = false;
  ++eventGeneration_;
  ++joinGeneration_;
  meetingEventsEnabled_ = false;
  framesEnabled_ = false;
  if (client_) {
    client_->set_frame_sink(nullptr); // Drain producers before releasing buffers.
    for (auto id : videoSubscriptions_.keys()) client_->unsubscribe_video(id);
    for (auto id : shareSubscriptions_) client_->unsubscribe_share(id);
    client_->set_auto_admit(false);
  }
  videoSubscriptions_.clear();
  pendingVideoSubscriptions_.clear();
  subscriptionTimer_.stop();
  demandBatchTimer_.stop();
  shareSubscriptions_.clear();
  frames_.clear();
  // Audio-only is a per-call choice: the next call starts with video. Not
  // setAudioOnly(false), which would resubscribe while state_ may still read
  // InMeeting during teardown.
  if (audioOnly_.exchange(false)) {
    frames_.setEnabled(!videoSuspended_);
    emit audioOnlyChanged();
    log_.write(QStringLiteral("audio-only"), QStringLiteral("off at end of call; the next call receives video"));
  }
  selfId_ = 0;
  audioLevels_.clear(); audioPeaks_.clear();
  audioLevelTimes_.clear();
  selfAudioLevel_ = 0; selfAudioPeak_ = 0; selfAudioClipping_ = false;
  emit audioLevelsChanged();
  initialMediaPending_ = false;
  audioConnected_ = false;
  reachedMeeting_ = false;
  ownerRetried_ = true;
  joinParams_ = {};
  meetingJoinUrl_.clear();
  meetingPasscode_.clear();
  emit meetingLinkChanged();
  participants_.clear();
  participantModel_.update({});
  waitingRoom_.clear();
  chatMessages_.clear();
  chatUnread_ = 0;
  emit chatUnreadChanged();
  activeSpeaker_ = lastOtherSpeaker_ = 0;
  budgetSpeaker_.reset();
  speakerPromoteTimer_.stop();
  videoCapacity_.reset();
  videoCapacityTimer_.stop();
  sourceFps_ = 0; slowerVotes_ = 0; applyPresentationPeriod();
  lastPresentTickNs_ = presentEpochNs_ = lastRateCheckNs_ = -1;
  frameNotifyTimer_.stop(); pendingFrameSignals_.clear(); levelsDeferred_ = false;
  localIsHost_ = false;
  selfRole_.clear();
  micMuted_ = true;
  videoOn_ = false;
  cameraError_.clear();
  emit cameraErrorChanged();
  closeShareSheet();
  shareSoundState_={}; shareSoundNote_.clear();
  shareState_ = zc::ShareState::Idle;
  shareNote_.clear();
  aiCompanionOn_ = false;
  aiCompanionStatus_ = QStringLiteral("Off");
  aiCompanionLabel_ = QStringLiteral("AI off");
  aiCompanionHint_.clear();
  aiDetail_ = QStringLiteral("Not enabled");
  videoPermissionState_ = QStringLiteral("Unavailable");
  videoPermissionReason_.clear();
  videoPermissionDetail_ = QStringLiteral("Video permission is checked after joining.");
  emit framesReset();
  emit participantsChanged();
  emit waitingRoomChanged();
  emit chatMessagesChanged();
  emit activeSpeakerChanged();
  emit micMutedChanged();
  emit videoOnChanged();
  emit sharingChanged();
  emit aiCompanionChanged();
  emit videoPermissionChanged();
}

void AppController::leave() {
  if (!client_ || !zc::can_leave(state_)) return;
  state_ = zc::MeetingState::Leaving;
  stateDetail_ = QStringLiteral("Leaving meeting");
  resetMeeting();
  emit meetingStateChanged();
  if (client_) client_->leave();
}

void AppController::toggleMic() {
  if (!client_ || !inMeeting()) {
    return;
  }
  micMuted_ = !micMuted_;
  if (!initialMediaPending_) client_->set_mic_muted(micMuted_);
  emit micMutedChanged();
}

void AppController::toggleVideo() {
  if (!client_ || !inMeeting()) {
    return;
  }
  cameraError_.clear();
  emit cameraErrorChanged();
  // Video does not depend on joining meeting audio. Only callbacks change the bar.
  joinParams_.start_video_off = videoOn_;
  client_->set_video_on(!videoOn_);
}

void AppController::toggleHand() {
  if (!client_ || !inMeeting()) return;
  for (const auto& value : participants_) {
    const auto participant = value.toMap();
    if (participant.value(QStringLiteral("self")).toBool()) {
      client_->raise_hand(!participant.value(QStringLiteral("handRaised")).toBool());
      return;
    }
  }
}

void AppController::cancelShare() {
  shareSoundKeys_.clear();
  if (client_) { client_->set_share_sound({}); client_->stop_share(); }
  emit shareSoundChanged();
}

void AppController::toggleShare() {
  if (!client_ || !inMeeting()) return;
  shareSheetOpen_=true;
  client_->watch_audio_apps(true);
  emit shareSheetChanged(); emit shareSoundChanged();
}
void AppController::closeShareSheet() {
  shareSheetOpen_=false;
  if (client_) client_->watch_audio_apps(false);
  emit shareSheetChanged();
}
void AppController::confirmShare() {
  if (!client_ || !inMeeting()) return;
  if (!sharing() && shareCanStart()) {
    if (sharePicture_) client_->start_share_screen(); else if (!shareSoundThroughMic()) client_->start_share_audio();
  }
  closeShareSheet();
}
void AppController::chooseSharePicture(bool picture) {
  if (picture==sharePicture_) return;
  sharePicture_=picture;
  if (client_ && (sharing() || shareSoundSelected())) {
    client_->set_share_picture(picture);
  }
  emit shareSheetChanged(); emit shareSoundChanged(); emit sharingChanged();
}
void AppController::toggleShareSound(const QString& key) {
  if (shareSoundKeys_.contains(key)) shareSoundKeys_.removeAll(key); else shareSoundKeys_.append(key);
  std::vector<std::string> keys; for (const auto& k:shareSoundKeys_) keys.push_back(k.toStdString());
  if (client_) client_->set_share_sound(keys);
  emit shareSoundChanged();
}
void AppController::setShareSoundGain(float db) {
  if (!std::isfinite(db)) return;
  shareSoundGain_=std::clamp(db,-60.f,12.f);
  if (client_) client_->set_share_audio_level(shareSoundGain_);
  emit shareSoundChanged();
}
QVariantList AppController::shareAudioApps() const {
  QVariantList result; QStringList present;
  for (const auto& app:shareApps_) {
    const auto key=fromUtf8(app.key); present.append(key);
    result.append(QVariantMap{{"key",key},{"name",fromUtf8(app.name)},{"media",fromUtf8(app.media)},
      {"level",app.level},{"selected",shareSoundKeys_.contains(key)},{"gone",false}});
  }
  for (const auto& key:shareSoundKeys_) if (!present.contains(key))
    result.append(QVariantMap{{"key",key},{"name",shareSoundNames_.value(key,key)},{"media","Waiting for app to play again"},
      {"level",0.f},{"selected",true},{"gone",true}});
  return result;
}
QString AppController::shareSummary() const {
  QStringList names;
  for (const auto& key:shareSoundKeys_) names.append(shareSoundNames_.value(key,key));
  return (sharePicture_?QStringLiteral("Screen or window"):QStringLiteral("No picture"))+
    (names.isEmpty()?QStringLiteral(" · voice only"):QStringLiteral(" + ♪ ")+names.join(" + ")+
      (shareSoundThroughMic()?QStringLiteral(" through your mic · Mute silences music"):QStringLiteral(" via share audio")));
}
QString AppController::shareChipSummary() const {
  if (sharing()) {
    if (client_ && client_->engine_computer_sound())
      return QStringLiteral("Computer sound (Zoom engine) · ")+
        (shareSoundKeys_.isEmpty()?QStringLiteral("Screen or window"):shareSummary());
    return shareSummary();
  }
  QStringList names;
  for (const auto& key:shareSoundKeys_) names.append(shareSoundNames_.value(key,key));
  return names.isEmpty()?QStringLiteral("Real microphone · virtual source retained until leave"):
    names.join(" + ")+QStringLiteral(" through your mic · Mute silences music");
}
void AppController::on_audio_apps(const std::vector<zc::AudioApp>& apps) {
  QMetaObject::invokeMethod(this,[this,apps,generation=eventGeneration_.load()] {
    if (generation!=eventGeneration_) return;
    if (shareApps_==apps) return;
    shareApps_=apps;
    for (const auto& a:apps) shareSoundNames_[fromUtf8(a.key)]=fromUtf8(a.name);
    emit shareSoundChanged();
  },Qt::QueuedConnection);
}
void AppController::on_share_audio_state(const zc::ShareAudioState& state) {
  QMetaObject::invokeMethod(this,[this,state,generation=eventGeneration_.load()] {
    if (generation!=eventGeneration_) return;
    shareSoundState_=state;
    shareSoundNote_=!state.error.empty()?fromUtf8(state.error):state.missing?QStringLiteral("Waiting for selected app to play again"):
      state.silent_seconds>8 && !shareSoundKeys_.isEmpty() && (sharing() || shareSoundSelected())?QStringLiteral("Selected sound silent · %1 s").arg(state.silent_seconds):state.through_mic && state.muted && shareSoundSelected()?QStringLiteral("Mic muted · voice and music are silent"):QString();
    emit shareSoundChanged();
  },Qt::QueuedConnection);
}

void AppController::setChatVisible(bool visible) {
  if (chatVisible_ == visible) return;
  chatVisible_ = visible;
  if (visible && chatUnread_ != 0) {
    chatUnread_ = 0;
    emit chatUnreadChanged();
  }
  emit chatVisibleChanged();
}

void AppController::sendChat(const QString& text) {
  const QString trimmed = text.trimmed();
  if (client_ && inMeeting() && !trimmed.isEmpty()) {
    client_->send_chat(trimmed.toStdString());
  }
}

void AppController::enableAiCompanion() {
  if (client_ && inMeeting()) {
    client_->enable_ai_companion();
  }
}

void AppController::disableAiCompanion() {
  if (client_ && inMeeting()) {
    client_->disable_ai_companion();
  }
}

// A and the AI status button: stop a running summary, otherwise start one.
void AppController::toggleAiCompanion() {
  if (aiCompanionOn_) {
    disableAiCompanion();
  } else {
    enableAiCompanion();
  }
}

void AppController::selectCamera(const QString& id) {
  if (!client_) return;
  cameraError_.clear();
  emit cameraErrorChanged();
  client_->select_camera(id.toStdString());
}

void AppController::on_cameras(const std::vector<zc::CameraDevice>& cameras) {
  QMetaObject::invokeMethod(this, [this, cameras] {
    cameras_.clear();
    for (const auto& device : cameras) cameras_.append(QVariantMap{
      {QStringLiteral("id"), fromUtf8(device.id)},
      {QStringLiteral("name"), fromUtf8(device.name)},
      {QStringLiteral("selected"), device.is_selected}});
    emit camerasChanged();
  }, Qt::QueuedConnection);
}

// A pick is the remembered preference: saved, pushed to core (which queues it
// before SDK init), and shown optimistically until the next device refresh.
void AppController::selectMicrophone(const QString& id) {
  if (!client_ || id.isEmpty()) {
    return;
  }
  QString name = preferredMicName_;
  for (const auto& d : lastMics_) if (fromUtf8(d.id) == id) name = fromUtf8(d.name);
  preferredMic_ = id; preferredMicName_ = name;
  saveSetting(QStringLiteral("audio/microphone"), id);
  saveSetting(QStringLiteral("audio/microphoneName"), name);
  if (notice_.microphone && notice_.id == id) setDeviceNotice({});
  client_->select_mic(id.toStdString());
  selectedMicrophone_ = id;
  refreshAudioDevices();
  selectedMicrophone_ = id;
  emit audioDevicesChanged();
}

void AppController::selectSpeaker(const QString& id) {
  if (!client_ || id.isEmpty()) {
    return;
  }
  QString name = preferredSpeakerName_;
  for (const auto& d : lastSpeakers_) if (fromUtf8(d.id) == id) name = fromUtf8(d.name);
  preferredSpeaker_ = id; preferredSpeakerName_ = name;
  saveSetting(QStringLiteral("audio/speaker"), id);
  saveSetting(QStringLiteral("audio/speakerName"), name);
  if (!notice_.microphone && notice_.id == id) setDeviceNotice({});
  if (speakerTestActive_) client_->stop_speaker_test();
  client_->select_speaker(id.toStdString());
  selectedSpeaker_ = id;
  refreshAudioDevices();
  selectedSpeaker_ = id;
  emit audioDevicesChanged();
}

QString AppController::preferredMicrophoneName() const {
  return preferredMic_.isEmpty() ? QString() : omaroom::describeAudioDevice(preferredMic_, preferredMicName_.isEmpty() ? preferredMic_ : preferredMicName_, true).displayName;
}
QString AppController::preferredSpeakerName() const {
  return preferredSpeaker_.isEmpty() ? QString() : omaroom::describeAudioDevice(preferredSpeaker_, preferredSpeakerName_.isEmpty() ? preferredSpeaker_ : preferredSpeakerName_, false).displayName;
}

QString AppController::audioDeviceStatus() const {
  if (!client_) return QStringLiteral("unavailable");
  if (lastMics_.empty() && lastSpeakers_.empty()) return QStringLiteral("starting");
  if (lastMics_.empty()) return QStringLiteral("noMicrophones");
  return QStringLiteral("ready");
}

void AppController::testSpeaker() {
  if (!client_) return;
  if (speakerTestActive_) { client_->stop_speaker_test(); return; }
  if (selectedSpeaker_.isEmpty()) return;
  speakerTestError_.clear();
  client_->test_speaker(selectedSpeaker_.toStdString());
}

void AppController::stopSpeakerTest() { if (client_) client_->stop_speaker_test(); }

void AppController::on_speaker_test(bool playing, const std::string& error) {
  const QString copied = fromUtf8(error);
  QMetaObject::invokeMethod(this, [this, playing, copied] {
    speakerTestActive_ = playing;
    speakerTestError_ = copied;
    emit speakerTestChanged();
  }, Qt::QueuedConnection);
}

void AppController::setDeviceNotice(DeviceNotice notice) {
  notice_ = std::move(notice);
  emit deviceNoticeChanged();
}

void AppController::acceptDeviceNotice() {
  const auto notice = notice_;
  setDeviceNotice({});
  if (notice.id.isEmpty()) return;
  if (notice.microphone) selectMicrophone(notice.id); else selectSpeaker(notice.id);
}

void AppController::dismissDeviceNotice() { setDeviceNotice({}); }

// S1/S2: say so on fallback, offer (never switch to) a new device, and offer
// Undo when the remembered device returns and core switches back to it.
void AppController::noticeDeviceChange(bool microphone, const std::vector<zc::AudioDevice>& before,
                                       const std::vector<zc::AudioDevice>& after) {
  const QString& preferred = microphone ? preferredMic_ : preferredSpeaker_;
  const auto change = omaroom::audioDeviceChange(before, after, preferred, microphone);
  const auto name = [microphone](const QString& id, const QString& raw) {
    return omaroom::describeAudioDevice(id, raw, microphone).displayName;
  };
  switch (change.kind) {
    case omaroom::AudioDeviceChange::None: return;
    case omaroom::AudioDeviceChange::Fallback:
      // A mic fallback outranks a speaker one from the same unplug.
      if (!microphone && notice_.microphone && notice_.action == QStringLiteral("Choose")) return;
      setDeviceNotice({name(change.id, change.name) + QStringLiteral(" disconnected") +
                       (change.otherName.isEmpty() ? QString() : QStringLiteral(" · now using ") + name(change.otherId, change.otherName)),
                       QStringLiteral("Choose"), QStringLiteral("D"), QStringLiteral("info"), {}, microphone});
      break;
    case omaroom::AudioDeviceChange::Returned:
      if (!microphone && notice_.microphone && notice_.tone == QStringLiteral("good")) return;
      setDeviceNotice({name(change.id, change.name) + QStringLiteral(" is back · switched back"),
                       change.otherId.isEmpty() ? QString() : QStringLiteral("Undo"), QStringLiteral("U"), QStringLiteral("good"),
                       change.otherId, microphone});
      break;
    case omaroom::AudioDeviceChange::Arrived:
      if (!microphone && notice_.microphone && !notice_.text.isEmpty()) return;
      setDeviceNotice({name(change.id, change.name) + QStringLiteral(" connected"),
                       QStringLiteral("Use it"), QStringLiteral("U"), QStringLiteral("info"), change.id, microphone});
      break;
  }
  log_.write(QStringLiteral("audio-devices"), notice_.text);
}

QVariantList AppController::deviceRows(const std::vector<zc::AudioDevice>& devices, bool microphone, QStringList* hidden) const {
  QVariantList rows;
  const QString& preferred = microphone ? preferredMic_ : preferredSpeaker_;
  const QString& preferredName = microphone ? preferredMicName_ : preferredSpeakerName_;
  const int noise = mediaSettings_.value(QStringLiteral("noise"), -1).toInt();
  bool preferredPresent = preferred.isEmpty();
  for (const auto& device : devices) {
    const QString id = fromUtf8(device.id), name = fromUtf8(device.name);
    const auto label = omaroom::describeAudioDevice(id, name, microphone);
    if (label.hidden) { if (hidden) hidden->append(name); continue; }
    if (id == preferred) preferredPresent = true;
    QString detail = label.detail;
    auto append = [&](const QString& part) { detail = detail.isEmpty() ? part : detail + QStringLiteral(" · ") + part; };
    if (microphone) {
      for (const auto& camera : cameras_)
        if (camera.toMap().value(QStringLiteral("name")).toString().startsWith(label.displayName)) { append(QStringLiteral("camera mic")); break; }
      // Device default and Off both use original input on the Wave XLR (noise_settings.h).
      if (name.contains(QLatin1String("Wave XLR")) && noise <= 0) append(QStringLiteral("original input"));
    }
    rows.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name},
      {QStringLiteral("displayName"), label.displayName}, {QStringLiteral("detail"), detail},
      {QStringLiteral("selected"), device.is_selected}, {QStringLiteral("systemDefault"), device.is_system_default},
      {QStringLiteral("preferred"), !preferred.isEmpty() && id == preferred}, {QStringLiteral("present"), true},
      {QStringLiteral("group"), label.group}});
  }
  // The remembered device stays visible, dimmed, so the user sees why it returns.
  if (!preferredPresent && !devices.empty()) {
    const auto label = omaroom::describeAudioDevice(preferred, preferredName.isEmpty() ? preferred : preferredName, microphone);
    rows.prepend(QVariantMap{{QStringLiteral("id"), preferred}, {QStringLiteral("name"), preferredName},
      {QStringLiteral("displayName"), label.displayName}, {QStringLiteral("detail"), QStringLiteral("disconnected · switches back when it returns")},
      {QStringLiteral("selected"), false}, {QStringLiteral("systemDefault"), false}, {QStringLiteral("preferred"), true},
      {QStringLiteral("present"), false}, {QStringLiteral("group"), QString()}});
  }
  return rows;
}

QVariantMap AppController::parseMeetingInput(const QString& input) const {
  return parsedMeetingInput(input);
}

QString AppController::recoveryBanner() const {
  return state_ == zc::MeetingState::Reconnecting
      ? QStringLiteral("Reconnecting · %1 s · Please wait").arg(reconnectElapsed_.isValid() ? reconnectElapsed_.elapsed()/1000 : 0)
      : QString();
}
QString AppController::meetingAction() const {
  if (action_ == zc::MeetingAction::Retry) return QStringLiteral("Retry");
  if (action_ == zc::MeetingAction::Back) return QStringLiteral("Back");
  return QStringLiteral("Wait");
}
void AppController::on_sdk_status(int status, int result) {
  omaroom::crashlog::sdk_status(status,result);
  if (status != 6 || result != 63) return;  // MEETING_FAIL_UNABLE_TO_JOIN_EXTERNAL_MEETING
  QMetaObject::invokeMethod(this, [this, generation = eventGeneration_.load()] {
    if (generation == eventGeneration_) setBrowserJoinUrl(joinBrowserUrl_);
  }, Qt::QueuedConnection);
}
void AppController::on_meeting_notice(const std::string& message) {
  const auto notice = fromUtf8(message);
  QMetaObject::invokeMethod(this, [this, notice] { meetingNotice_ = notice; emit meetingStateChanged(); }, Qt::QueuedConnection);
}
void AppController::on_sign_in_required() {
  QMetaObject::invokeMethod(this, [this] {
    tokenNotice_ = QStringLiteral("Meeting authorization expired. Sign in again before your next join; this meeting can continue.");
    emit authChanged();
  }, Qt::QueuedConnection);
}
void AppController::on_meeting_action(zc::MeetingAction action) {
  QMetaObject::invokeMethod(this, [this, action] { action_ = action; }, Qt::QueuedConnection);
}
void AppController::backToJoin() {
  if (state_ != zc::MeetingState::Failed && state_ != zc::MeetingState::Ended) return;
  retryParams_ = {};
  state_ = zc::MeetingState::Idle;
  stateDetail_.clear();
  action_ = zc::MeetingAction::Wait;
  emit meetingStateChanged();
}
void AppController::retryMeeting() {
  if (!canRetry()) return;
  joinParams_ = retryParams_;
  const auto route = retryRoute_;
  meetingEventsEnabled_ = true; framesEnabled_ = true;
  client_->set_frame_sink(this);
  initialMediaPending_ = true; reachedMeeting_ = false; ownerRetried_ = true;
  state_ = zc::MeetingState::Connecting;
  action_ = zc::MeetingAction::Wait;
  stateDetail_ = QStringLiteral("Preparing to rejoin");
  emit meetingStateChanged();
  if (route == zc::JoinRoute::Join || (useFake_ && !oauth_)) {
    enterMeeting(route, route == zc::JoinRoute::Join ? "" : "synthetic-zak");
    return;
  }
  struct Result { std::string zak; QString error; };
  auto result = std::make_shared<Result>();
  const auto oauth = oauth_;
  const auto generation = ++joinGeneration_;
  auto* worker = QThread::create([oauth, result] {
    try { result->zak = oauth->get_zak(); if (result->zak.empty()) result->error = "Empty meeting token"; }
    catch (const std::exception&) { result->error = "Could not refresh meeting authorization. Sign in again, then retry."; }
  });
  connect(worker, &QThread::finished, this, [this, result, route, generation] {
    if (generation != joinGeneration_) return;
    if (!result->error.isEmpty()) {
      action_ = zc::MeetingAction::Retry;
      state_ = zc::MeetingState::Failed; stateDetail_ = result->error;
      emit meetingStateChanged(); return;
    }
    enterMeeting(route, result->zak);
  });
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start();
}

void AppController::on_audio_devices() {
  QMetaObject::invokeMethod(this, [this] { refreshAudioDevices(); }, Qt::QueuedConnection);
}

void AppController::on_state(zc::MeetingState state, const std::string& detail) {
  if (state == zc::MeetingState::InMeeting) log_.phase(QStringLiteral("In meeting"));
  omaroom::crashlog::state(static_cast<int>(state));
  const QString copiedDetail = fromUtf8(detail);
  log_.write(QStringLiteral("state"), stateName(state) + QStringLiteral(": ") + copiedDetail);
  QMetaObject::invokeMethod(
      this,
      [this, state, copiedDetail, generation = eventGeneration_.load()] {
        if (generation != eventGeneration_) return;
        if (state_ == zc::MeetingState::Leaving && zc::can_leave(state)) return;
        if (state == zc::MeetingState::InMeeting) {
          linkConnecting_ = false;
          reachedMeeting_ = true;
        }
        if (state == zc::MeetingState::Failed && action_ != zc::MeetingAction::Back &&
            zc::retry_as_owner_join(joinRoute_, ownerRetried_, reachedMeeting_)) {
          retryAsOwnerJoin(copiedDetail);
          return;
        }
        if (state == zc::MeetingState::Reconnecting && state_ != state) reconnectElapsed_.start();
        if (state == zc::MeetingState::Failed && action_ == zc::MeetingAction::Wait) action_ = zc::MeetingAction::Retry;
        if (state == zc::MeetingState::Ended && action_ == zc::MeetingAction::Wait) action_ = zc::MeetingAction::Back;
        const bool preparingLink = linkConnecting_ && pendingLink_.isEmpty() && !reachedMeeting_ && state == zc::MeetingState::Idle;
        state_ = preparingLink ? zc::MeetingState::Connecting : state;
        if (state == zc::MeetingState::InMeeting) demandBatchTimer_.start();
        stateDetail_ = copiedDetail;
        if (state == zc::MeetingState::Idle) {
          if (copiedDetail == QStringLiteral("SDK audio settings ready")) sdkReady_ = true;
          if (routePending_ && sdkReady_) {
            const auto zak = pendingZak_;
            enterMeeting(pendingRoute_, zak);
          }
          refreshAudioDevices();
        }
        if (state == zc::MeetingState::Ended || state == zc::MeetingState::Failed) {
          sdkStarting_ = false;
          linkConnecting_ = false;
          resetMeeting();
        }
        tryLinkJoin();
        applyInitialMedia();
        emit meetingStateChanged();
      },
      Qt::QueuedConnection);
}

void AppController::on_participants(const std::vector<zc::Participant>& all) {
  if (!framesEnabled_) return;
  // Frame callbacks may run before the queued participant model update.
  for (const auto& participant : all)
    if (participant.is_self) selfId_.store(participant.id);
  const auto copied = all;
  QMetaObject::invokeMethod(
      this,
      [this, copied, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
        markGuiActivity("participant-list-refresh");
        QVariantList participants;
        bool localIsHost = false;
        participants.reserve(static_cast<qsizetype>(copied.size()));
        for (const zc::Participant& participant : copied) {
          QVariantMap item;
          item.insert(QStringLiteral("id"), participant.id);
          item.insert(QStringLiteral("name"), fromUtf8(participant.name));
          item.insert(QStringLiteral("self"), participant.is_self);
          item.insert(QStringLiteral("host"), participant.is_host);
          item.insert(QStringLiteral("cohost"), participant.is_cohost);
          item.insert(QStringLiteral("muted"), participant.audio_muted);
          item.insert(QStringLiteral("videoOn"), participant.video_on);
          item.insert(QStringLiteral("sharing"), participant.sharing);
          item.insert(QStringLiteral("handRaised"), participant.hand_raised);
          item.insert(QStringLiteral("talking"), participant.talking);
          if (participant.is_self) {
            localIsHost = participant.is_host || participant.is_cohost;
            if (!initialMediaPending_) {
              if (micMuted_ != participant.audio_muted) {
                micMuted_ = participant.audio_muted;
                emit micMutedChanged();
              }
            }
            if (videoOn_ != participant.video_on) {
              videoOn_ = participant.video_on;
              emit videoOnChanged();
            }
          }
          participants.append(item);
        }

        const bool participantsDiffer = participants_ != participants;
        participants_ = participants;
        markGuiActivity("participant-model-update");
        participantModel_.update(participants_);
        applyShareDemands();
        // Camera-off can destroy a core renderer before the layout debounce.
        // Forget it now so a quick off/on still creates a fresh subscription.
        for (auto id : videoSubscriptions_.keys()) {
          const bool active = std::any_of(copied.begin(), copied.end(), [id](const auto& p) { return p.id == id && p.video_on; });
          if (!active) { client_->unsubscribe_video(id); videoSubscriptions_.remove(id); }
        }
        demandBatchTimer_.start();
        QString role;
        for (const zc::Participant& participant : copied) {
          if (participant.is_self) {
            role = participant.is_host     ? QStringLiteral("host")
                   : participant.is_cohost ? QStringLiteral("cohost")
                                           : QStringLiteral("participant");
          }
        }
        if (!role.isEmpty() && role != selfRole_) {
          log_.write(QStringLiteral("role"), QStringLiteral("role change: ") +
                                                 (selfRole_.isEmpty() ? QStringLiteral("(none)") : selfRole_) +
                                                 QStringLiteral(" -> ") + role);
          selfRole_ = role;
        }
        if (localIsHost_ != localIsHost) {
          localIsHost_ = localIsHost;
          client_->set_auto_admit(localIsHost_ && autoAdmit_);
          if (!localIsHost_) {
            waitingRoom_.clear();
            emit waitingRoomChanged();
          }
        }
        if (participantsDiffer) {
          markGuiActivity("participant-bindings");
          if (omaroom::environmentIsSet("OMAROOM_GUI_TRACE")) logTelemetry("participant-update",QString("rows=%1").arg(participants_.size()));
          emit participantsChanged();
          emit activeSpeakerChanged();
        }
      },
      Qt::QueuedConnection);
}

void AppController::setAutoAdmit(bool on) {
  if (autoAdmit_ == on) return;
  autoAdmit_ = on;
  saveSetting(QStringLiteral("waitingRoom/autoAdmit"), on);
  if (client_) client_->set_auto_admit(localIsHost_ && on);
  emit autoAdmitChanged();
}

void AppController::admit(uint id) {
  if (client_ && inMeeting() && localIsHost_) client_->admit(id);
}

void AppController::admitAll() {
  if (client_ && inMeeting() && localIsHost_) client_->admit_all();
}

void AppController::on_waiting_room(const std::vector<zc::WaitingRoomUser>& users) {
  QMetaObject::invokeMethod(this, [this, users, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
    waitingRoom_.clear();
    if (inMeeting() && localIsHost_) {
      for (const auto& user : users) {
        waitingRoom_.append(QVariantMap{{QStringLiteral("id"), user.id},
                                      {QStringLiteral("name"), fromUtf8(user.name)}});
      }
    }
    emit waitingRoomChanged();
  }, Qt::QueuedConnection);
}

void AppController::applyInitialMedia() {
  if (!client_ || !inMeeting() || !audioConnected_ || !initialMediaPending_) return;
  initialMediaPending_ = false;
  log_.write(QStringLiteral("media"), QStringLiteral("Audio connected; applying initial microphone/video preferences"));
  client_->set_mic_muted(micMuted_);
  client_->set_video_on(!joinParams_.start_video_off);
}

void AppController::on_audio_connected(bool connected) {
  if (connected) log_.phase(QStringLiteral("audio connected"));
  QMetaObject::invokeMethod(this, [this, connected, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
    audioConnected_ = connected;
    applyInitialMedia();
  }, Qt::QueuedConnection);
}

void AppController::on_active_speaker(zc::UserId id) {
  QMetaObject::invokeMethod(
      this,
      [this, id, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
        markGuiActivity("active-speaker-bindings");
        activeSpeaker_ = id;
        if (id && id != selfId_.load()) lastOtherSpeaker_ = id;
        emit activeSpeakerChanged();
        const qint64 wait = budgetSpeaker_.speaking(id, selfId_.load(), speakerClock_.elapsed());
        if (wait < 0) speakerPromoteTimer_.stop();
        else speakerPromoteTimer_.start(static_cast<int>(wait));
        demandBatchTimer_.start();
      },
      Qt::QueuedConnection);
}

void AppController::on_chat(const zc::ChatMessage& message) {
  const zc::ChatMessage copied = message;
  QMetaObject::invokeMethod(
      this,
      [this, copied, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
        QVariantMap item;
        item.insert(QStringLiteral("sender"), fromUtf8(copied.sender_name));
        item.insert(QStringLiteral("text"), fromUtf8(copied.text));
        item.insert(QStringLiteral("richText"), linkifyChat(fromUtf8(copied.text)));
        item.insert(QStringLiteral("timestamp"),
                    static_cast<qlonglong>(copied.timestamp_ms));
        chatMessages_.append(item);
        if (!chatVisible_ && copied.sender != selfId_.load()) {
          ++chatUnread_;
          emit chatUnreadChanged();
        }
        emit chatMessagesChanged();
      },
      Qt::QueuedConnection);
}

void AppController::on_ai_companion(bool on, const std::string& detail) {
  const QString copiedDetail = fromUtf8(detail);
  log_.write(QStringLiteral("ai"), (on ? QStringLiteral("on: ") : QStringLiteral("off: ")) + copiedDetail);
  QMetaObject::invokeMethod(
      this,
      [this, on, copiedDetail, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
        const omaroom::AiCompanionStatus status =
            omaroom::aiCompanionStatusFromDetail(on, copiedDetail, aiCompanionStatus_);
        aiCompanionOn_ = status.status == QLatin1String("On");
        aiCompanionStatus_ = status.status;
        aiCompanionLabel_ = status.label;
        aiCompanionHint_ = status.hint;
        aiDetail_ = copiedDetail;
        qCDebug(lcAi).noquote() << aiCompanionStatus_ << "|" << aiCompanionLabel_
                                << "|" << aiDetail_;
        emit aiCompanionChanged();
      },
      Qt::QueuedConnection);
}

void AppController::on_error(const std::string& what) {
  const QString copied = fromUtf8(what);
  log_.write(QStringLiteral("error"), copied);
  QMetaObject::invokeMethod(
      this,
      [this, copied] {
        if (copied.contains(QStringLiteral("share"), Qt::CaseInsensitive) || copied.contains(QStringLiteral("Sharing"))) {
          shareNote_=copied; emit sharingChanged();
        }
        if (copied.contains(QStringLiteral("Video")) || copied.contains(QStringLiteral("camera"), Qt::CaseInsensitive)) {
          cameraError_ = copied;
          emit cameraErrorChanged();
          return;
        }
        // Fatal core errors are followed by on_state(Failed). Do not turn a
        // non-fatal error during a join or meeting into "Unable to join".
        if (state_ == zc::MeetingState::Idle || state_ == zc::MeetingState::Ended ||
            state_ == zc::MeetingState::Failed) {
          setInlineError(copied);
        }
      },
      Qt::QueuedConnection);
}

uint AppController::speakerStageUser() const {
  uint first = 0;
  bool lastPresent = false;
  for (const auto& value : participants_) {
    const auto p = value.toMap();
    if (p.value("self").toBool()) continue;
    const uint id = p.value("id").toUInt();
    if (!first) first = id;
    if (id == activeSpeaker_) return id;
    if (id == lastOtherSpeaker_) lastPresent = true;
  }
  return lastPresent ? lastOtherSpeaker_ : first ? first : selfId_.load();
}
void AppController::setSelfViewCollapsed(bool collapsed) {
  if (collapsed == selfViewCollapsed_) return;
  selfViewCollapsed_ = collapsed;
  saveSetting(QStringLiteral("video/selfViewCollapsed"), collapsed);
  emit selfViewCollapsedChanged();
}
void AppController::setGallerySelfView(const QString& mode) {
  if ((mode != QStringLiteral("small") && mode != QStringLiteral("equal")) || mode == gallerySelfView_) return;
  gallerySelfView_ = mode;
  saveSetting(QStringLiteral("video/gallerySelfView"), mode);
  emit gallerySelfViewChanged();
}

void AppController::setSelfSharePreview(const QString& mode) {
  if ((mode != QStringLiteral("thumbnail") && mode != QStringLiteral("full") &&
       mode != QStringLiteral("none")) || mode == selfSharePreview_) return;
  selfSharePreview_ = mode;
  saveSetting(QStringLiteral("share/selfPreview"), mode);
  emit selfSharePreviewChanged();
}

void AppController::setShareFilmstripPosition(const QString& position) {
  if ((position != QStringLiteral("top") && position != QStringLiteral("bottom")) ||
      position == shareFilmstripPosition_) return;
  shareFilmstripPosition_ = position;
  saveSetting(QStringLiteral("share/filmstripPosition"), position);
  emit shareFilmstripPositionChanged();
}

void AppController::on_share_state(zc::ShareState state, const std::string& note) {
  const QString copied = fromUtf8(note);
  QMetaObject::invokeMethod(this, [this, state, copied, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
    shareState_ = state;
    if (state==zc::ShareState::PickerOpen) setVideoSuspended(false);
    if (state == zc::ShareState::Idle) on_stream_end(selfId_.load(), zc::StreamKind::Share);
    shareNote_ = copied;
    emit sharingChanged();
  }, Qt::QueuedConnection);
}

void AppController::on_noise_suppression(int requested, int actual, int offResult) {
  QMetaObject::invokeMethod(this,[this,requested,actual,offResult] {
    const QStringList names={"uninitialized", "Auto", "Low", "Medium", "High"};
    noiseStatus_=QStringLiteral("SDK suppression level: %1").arg(actual>=0 && actual<names.size()?names[actual]:"unknown");
    if (requested==0) noiseStatus_+=offResult==0?
      QStringLiteral(" · Off via original input accepted (no Linux read-back)"):
      QStringLiteral(" · Off not applied (SDK error %1)").arg(offResult);
    else if (actual!=requested) noiseStatus_+=QStringLiteral(" · requested level not applied");
    if (useFake_) noiseStatus_+=QStringLiteral(" · simulated");
    emit mediaSettingsChanged();
  },Qt::QueuedConnection);
}

void AppController::on_diagnostic(const std::string& detail) {
  log_.write(QStringLiteral("sdk"), fromUtf8(detail));
}

void AppController::on_frame(zc::UserId user, zc::StreamKind kind,
                             const zc::Frame& frame) {
  if (!framesEnabled_ || videoSuspended_ || audioOnly_) return;
  // Canonical local preview: accept SDK preview aliases and the fake's self
  // Video stream without confusing participant ids with remote video.
  if (kind == zc::StreamKind::Preview ||
      (kind == zc::StreamKind::Video && (user == 0 || user == selfId_.load()))) {
    user = 0;
    kind = zc::StreamKind::Preview;
  }
  if (kind == zc::StreamKind::Preview) {
    ++selfVideoFrames_;
    selfVideoLastMs_ = steadyMs();
    selfVideoWidth_ = frame.width;
    selfVideoHeight_ = frame.height;
  }
  if (!frames_.push(user, kind, frame, user!=selfId_.load())) {
    return;
  }
  if (kind == zc::StreamKind::Preview && !selfFrameSeen_.exchange(true)) log_.phase(QStringLiteral("first self frame"));
  else if (kind == zc::StreamKind::Video && !remoteFrameSeen_.exchange(true)) log_.phase(QStringLiteral("first remote video frame"));
  if (!zc::receive_optimization()) {
    QMetaObject::invokeMethod(this,[this,user,kind] {
      guiActivity_="frame-notification";
      if (!videoSuspended_ && !audioOnly_) dispatchFrame(FrameHub::key(user,kind));
    },Qt::QueuedConnection);
    return;
  }
  // One GUI wakeup per batch of arrivals, not one queued event per frame:
  // FrameHub remembers which streams arrived; the tick collects them.
  if (arrivalPosted_.exchange(true)) return;
  QMetaObject::invokeMethod(
      this,
      [this] {
        guiActivity_="frame-notification";
        arrivalPosted_=false;
        if (videoSuspended_ || audioOnly_) return;
        // Event-triggered, never an idle paint/poll timer.
        schedulePresentation();
      },
      Qt::QueuedConnection);
}

// Runs once a second while the camera is on. The rate counts every self frame
// the SDK hands us (raw renderer or pre-processor tap), before the frame hub.
void AppController::updateSelfVideo() {
  const auto previous = std::make_tuple(selfVideoState_, selfVideoFps_, selfVideoSize_);
  const auto now = steadyMs();
  if (!videoOn_ || !inMeeting()) {
    selfVideoTimer_.stop();
    selfVideoState_ = QStringLiteral("Off");
    selfVideoFps_ = 0;
    selfVideoSize_ = {};
    selfVideoOnSinceMs_ = 0;
  } else if (!selfVideoTimer_.isActive()) {
    selfVideoTimer_.start();
    selfVideoOnSinceMs_ = selfVideoTickMs_ = now;
    selfVideoFrames_ = 0;
    selfVideoState_ = QStringLiteral("Starting");
    selfVideoFps_ = 0;
  } else {
    const auto frames = selfVideoFrames_.exchange(0);
    const auto elapsed = std::max<qint64>(1, now - std::exchange(selfVideoTickMs_, now));
    selfVideoFps_ = static_cast<int>(std::lround(frames * 1000.0 / elapsed));
    const auto last = selfVideoLastMs_.load();
    if (last < selfVideoOnSinceMs_)
      selfVideoState_ = now - selfVideoOnSinceMs_ > kSelfVideoStartMs ? QStringLiteral("Stalled") : QStringLiteral("Starting");
    else if (now - last > kSelfVideoStallMs)
      selfVideoState_ = QStringLiteral("Stalled");
    else
      selfVideoState_ = selfVideoFps_ < kSelfVideoSlowFps ? QStringLiteral("Slow") : QStringLiteral("Live");
    if (last >= selfVideoOnSinceMs_)
      selfVideoSize_ = QSize(static_cast<int>(selfVideoWidth_.load()), static_cast<int>(selfVideoHeight_.load()));
  }
  if (previous != std::make_tuple(selfVideoState_, selfVideoFps_, selfVideoSize_)) emit selfVideoChanged();
}

void AppController::on_stream_end(zc::UserId user, zc::StreamKind kind) {
  if (kind == zc::StreamKind::Preview ||
      (kind == zc::StreamKind::Video && (user == 0 || user == selfId_.load()))) {
    user = 0;
    kind = zc::StreamKind::Preview;
  }
  frames_.end(user, kind);
  QMetaObject::invokeMethod(
      this,
      [this, user, kind] {
        pendingFrameSignals_.remove(FrameHub::key(user,kind));
        dispatchFrame(FrameHub::key(user,kind));
      },
      Qt::QueuedConnection);
}

void AppController::requestVideoPermission() {
  // Hosts and co-hosts may retry too: in a meeting this account does not own,
  // Zoom refuses them raw video until the privilege is granted.
  if (!client_ || !inMeeting()) {
    return;
  }
  client_->request_video_permission();
}

bool AppController::videoPermissionRetry() const {
  return videoPermissionState_ == QLatin1String("NeedsHostPermission") ||
         videoPermissionState_ == QLatin1String("Denied") ||
         (videoPermissionState_ == QLatin1String("Unavailable") && !videoPermissionReason_.isEmpty());
}

void AppController::signIn() {
  if (authState_ == QStringLiteral("Waiting for browser")) {
    return;
  }
  ++meetingsGeneration_;
  meetingsBusy_ = false;
  // Explicit account consent can change identity; discard the previous cache.
  if (!useFake_) {
    fileTask([] { omaroom::removeMeetingCache(); });
    meetings_.clear(); personalMeetingId_.clear(); personalMeetingUrl_.clear();
    emit meetingsChanged();
  }
  if (useFake_) {
    authState_ = QStringLiteral("Waiting for browser");
    authDetail_ = QStringLiteral("Completing synthetic sign-in…");
    emit authChanged();
    QPointer<AppController> guarded(this);
    QTimer::singleShot(250, this, [guarded] {
      if (!guarded) {
        return;
      }
      guarded->authState_ = QStringLiteral("Signed in");
      guarded->signedInName_ = QStringLiteral("Omaroom Test User");
      guarded->authDetail_.clear();

      emit guarded->authChanged();
    });
    return;
  }
  if (!oauth_) {
    authState_ = QStringLiteral("Signed out");
    authDetail_ = QStringLiteral("Zoom sign-in is unavailable.");
    emit authChanged();
    return;
  }
  refreshIdentity(true);
}

void AppController::checkMeetingOwnership(const QString& meetingInput) {
  if (linkConnecting_) return;
  const QVariantMap parsed = parsedMeetingInput(meetingInput);
  if (!parsed.value(QStringLiteral("valid")).toBool() ||
      authState_ != QStringLiteral("Signed in")) {
    meetingOwnership_.clear();
    ownershipMeetingId_.clear();
    meetingOwned_ = false;
    ownershipChecking_ = false;
    ++ownershipGeneration_;
    setBrowserJoinUrl({});
    emit ownershipChanged();
    return;
  }

  const QString meetingId = parsed.value(QStringLiteral("meetingId")).toString();
  const QString browserUrl = omaroom::browserJoinLink(meetingId, parsed.value(QStringLiteral("passcode")).toString());
  setBrowserJoinUrl({});
  ownershipMeetingId_ = meetingId;
  ownershipChecking_ = true;
  meetingOwnership_ = QStringLiteral("Checking meeting host…");
  meetingOwned_ = false;
  const unsigned generation = ++ownershipGeneration_;
  emit ownershipChanged();

  if (useFake_ && !oauth_) {
    QTimer::singleShot(180, this, [this, generation, meetingId] {
      if (generation != ownershipGeneration_ ||
          meetingId != ownershipMeetingId_) {
        return;
      }
      ownershipChecking_ = false;
      meetingOwned_ = true;
      meetingOwnership_ = QStringLiteral("You host this meeting");
      emit ownershipChanged();
    });
    return;
  }

  const std::shared_ptr<zc::OAuthClient> oauth = oauth_;
  QPointer<AppController> guarded(this);
  std::thread([oauth, guarded, generation, meetingId, browserUrl] {
    try {
      const bool owned = oauth->meeting_owned_by_me(meetingId.toStdString());
      QMetaObject::invokeMethod(
          guarded.data(),
          [guarded, generation, meetingId, owned] {
            if (!guarded || generation != guarded->ownershipGeneration_ ||
                meetingId != guarded->ownershipMeetingId_) {
              return;
            }
            guarded->ownershipChecking_ = false;
            guarded->meetingOwned_ = owned;
            guarded->meetingOwnership_ =
                owned ? QStringLiteral("You host this meeting")
                      : QStringLiteral("Hosted by someone else");
            emit guarded->ownershipChanged();
          },
          Qt::QueuedConnection);
    } catch (const std::exception& exception) {
      const QString detail = fromUtf8(exception.what());
      QMetaObject::invokeMethod(
          guarded.data(),
          [guarded, generation, meetingId, detail, browserUrl] {
            if (!guarded || generation != guarded->ownershipGeneration_ ||
                meetingId != guarded->ownershipMeetingId_) {
              return;
            }
            guarded->ownershipChecking_ = false;
            guarded->meetingOwned_ = false;
            // Meetings on this account resolve even when another user hosts
            // them; 404 means another account's meeting (or a mistyped ID).
            const bool elsewhere =
                detail.contains(QStringLiteral("HTTP 404")) || detail.contains(QStringLiteral("Zoom code=3001"));
            guarded->meetingOwnership_ =
                elsewhere ? QStringLiteral("Not on your Zoom account. Omaroom can't join other accounts' meetings yet.")
                          : QStringLiteral("Could not check host. Try again shortly.");
            if (elsewhere) guarded->setBrowserJoinUrl(browserUrl);
            emit guarded->ownershipChanged();
          },
          Qt::QueuedConnection);
    }
  }).detach();
}

void AppController::on_raw_recording_permission(bool granted,
                                                 bool recordingStarted) {
  (void)granted;
  (void)recordingStarted;
  const zc::VideoPermissionState permission =
      client_ ? client_->video_permission_state()
              : zc::VideoPermissionState::Unavailable;
  const QString reason =
      client_ ? QString::fromStdString(client_->video_permission_reason()) : QString();
  QMetaObject::invokeMethod(
      this,
      [this, permission, reason, generation = eventGeneration_.load()] {
    if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
        videoPermissionState_ = videoPermissionName(permission);
        videoPermissionReason_ = reason;
        videoPermissionDetail_ = reason.isEmpty() ? videoPermissionDescription(permission) : reason;
        emit videoPermissionChanged();
      },
      Qt::QueuedConnection);
}

void AppController::on_video_capacity_limited(zc::UserId id) {
  QMetaObject::invokeMethod(
      this,
      [this, id, generation = eventGeneration_.load()] {
        if (generation != eventGeneration_ || !meetingEventsEnabled_) return;
        if (!videoCapacity_.shrink(speakerClock_.elapsed())) return;
        log_.write(QStringLiteral("video-budget"),
                   QStringLiteral("units=%1 reason=refused user=%2").arg(videoCapacity_.units).arg(id));
        videoCapacityTimer_.start();  // restarts: growth waits a full period
        demandBatchTimer_.start();
      },
      Qt::QueuedConnection);
}

QString AppController::stateName(zc::MeetingState state) {
  switch (state) {
    case zc::MeetingState::Idle: return QStringLiteral("Ready to join");
    case zc::MeetingState::Connecting: return QStringLiteral("Connecting");
    case zc::MeetingState::WaitingForHost: return QStringLiteral("Waiting for host");
    case zc::MeetingState::InWaitingRoom: return QStringLiteral("Waiting room");
    case zc::MeetingState::InMeeting: return QStringLiteral("In meeting");
    case zc::MeetingState::Reconnecting: return QStringLiteral("Reconnecting");
    case zc::MeetingState::Leaving: return QStringLiteral("Leaving meeting");
    case zc::MeetingState::Ended: return QStringLiteral("Meeting ended");
    case zc::MeetingState::Failed: return QStringLiteral("Unable to join");
  }
  return QStringLiteral("Unknown");
}

QString AppController::videoPermissionName(zc::VideoPermissionState state) {
  switch (state) {
    case zc::VideoPermissionState::Granted:
      return QStringLiteral("Granted");
    case zc::VideoPermissionState::NeedsHostPermission:
      return QStringLiteral("NeedsHostPermission");
    case zc::VideoPermissionState::Requested:
      return QStringLiteral("Requested");
    case zc::VideoPermissionState::Denied:
      return QStringLiteral("Denied");
    case zc::VideoPermissionState::Unavailable:
      return QStringLiteral("Unavailable");
  }
  return QStringLiteral("Unavailable");
}

QString AppController::videoPermissionDescription(
    zc::VideoPermissionState state) {
  switch (state) {
    case zc::VideoPermissionState::Granted:
      return QStringLiteral("Video permission granted.");
    case zc::VideoPermissionState::NeedsHostPermission:
      return QStringLiteral("Ask the host for video access when you are ready.");
    case zc::VideoPermissionState::Requested:
      return QStringLiteral(
          "Waiting for the host to allow the recording request.");
    case zc::VideoPermissionState::Denied:
      return QStringLiteral("The host denied the video permission request.");
    case zc::VideoPermissionState::Unavailable:
      return QStringLiteral("Video is unavailable for this meeting.");
  }
  return QStringLiteral("Video is unavailable for this meeting.");
}

QVariantMap AppController::parsedMeetingInput(const QString& input) {
  QString meetingId;
  QString passcode;
  const QString trimmed = input.trimmed();
  QString digitsOnly = trimmed;
  digitsOnly.remove(QRegularExpression(QStringLiteral("[\\s-]")));
  const QRegularExpression idPattern(QStringLiteral("^[0-9]{9,11}$"));

  if (idPattern.match(digitsOnly).hasMatch()) {
    meetingId = digitsOnly;
  } else {
    const QUrl url = QUrl::fromUserInput(trimmed);
    const QString scheme = url.scheme().toLower();
    const QUrlQuery query(url);
    if (scheme == QStringLiteral("zoommtg") ||
        scheme == QStringLiteral("zoomus")) {
      meetingId = query.queryItemValue(QStringLiteral("confno"));
      if (meetingId.isEmpty()) {
        meetingId = query.queryItemValue(QStringLiteral("meetingId"));
      }
      passcode = query.queryItemValue(QStringLiteral("pwd"), QUrl::FullyDecoded);
    } else if (scheme == QStringLiteral("http") ||
               scheme == QStringLiteral("https")) {
      const QString host = url.host().toLower();
      if (host == QStringLiteral("zoom.us") ||
          host.endsWith(QStringLiteral(".zoom.us"))) {
        const QRegularExpressionMatch match = QRegularExpression(
            QStringLiteral("(?:^|/)j/([0-9]{9,11})(?:/|$)"))
                                                  .match(url.path());
        if (match.hasMatch()) {
          meetingId = match.captured(1);
          passcode = query.queryItemValue(QStringLiteral("pwd"), QUrl::FullyDecoded);
        }
      }
    }
  }

  meetingId.remove(QRegularExpression(QStringLiteral("[\\s-]")));
  const bool valid = idPattern.match(meetingId).hasMatch();
  QVariantMap result;
  result.insert(QStringLiteral("valid"), valid);
  result.insert(QStringLiteral("meetingId"), valid ? meetingId : QString());
  result.insert(QStringLiteral("passcode"), valid ? passcode : QString());
  return result;
}

void AppController::setInlineError(const QString& detail) {
  log_.write(QStringLiteral("inline-error"), detail);
  state_ = zc::MeetingState::Failed;
  resetMeeting();
  stateDetail_ = detail;
  emit meetingStateChanged();
}

void AppController::setBrowserJoinUrl(const QString& url) {
  if (url == browserJoinUrl_) return;
  browserJoinUrl_ = url;
  emit browserJoinUrlChanged();
}

void AppController::refreshAudioDevices() {
  if (!client_) return;
  on_cameras(client_->cameras());
  const auto mics = client_->mics(), speakers = client_->speakers();
  noticeDeviceChange(true, lastMics_, mics);
  noticeDeviceChange(false, lastSpeakers_, speakers);
  lastMics_ = mics; lastSpeakers_ = speakers;
  // "selected" is the SDK's device; never substitute the system default.
  const auto selectedId = [](const std::vector<zc::AudioDevice>& list) {
    for (const auto& d : list) if (d.is_selected) return fromUtf8(d.id);
    return QString();
  };
  selectedMicrophone_ = selectedId(mics);
  selectedSpeaker_ = selectedId(speakers);
  hiddenSpeakers_.clear();
  microphones_ = deviceRows(mics, true, nullptr);
  speakers_ = deviceRows(speakers, false, &hiddenSpeakers_);
  // S4: Zoom is on another mic than PipeWire's default, and not by the user's choice.
  microphoneMismatch_.clear();
  const zc::AudioDevice* system = nullptr; const zc::AudioDevice* used = nullptr;
  for (const auto& d : mics) { if (d.is_system_default) system = &d; if (d.is_selected) used = &d; }
  if (system && used && system != used && fromUtf8(used->id) != preferredMic_) {
    const auto label = [](const zc::AudioDevice& d) { return omaroom::describeAudioDevice(fromUtf8(d.id), fromUtf8(d.name), true).displayName; };
    microphoneMismatch_ = QStringLiteral("System default is %1 · Zoom is on %2.").arg(label(*system), label(*used));
  }
  emit audioDevicesChanged();
}

void AppController::maintainToken() {
  if (!oauth_ || tokenRefreshBusy_ || authState_ != QStringLiteral("Signed in")) return;
  tokenRefreshBusy_ = true;
  const auto oauth = oauth_;
  const auto generation = authGeneration_;
  auto notice = std::make_shared<QString>();
  auto* worker = QThread::create([oauth, notice] {
    try { oauth->refresh_if_needed(); }
    catch (const std::exception&) { *notice = QStringLiteral("Could not refresh sign-in. Sign in again before your next join; this meeting can continue."); }
  });
  connect(worker, &QThread::finished, this, [this, notice, generation] {
    tokenRefreshBusy_ = false;
    if (generation != authGeneration_) return;
    if (tokenNotice_ != *notice) {
      tokenNotice_ = *notice;
      log_.write(QStringLiteral("auth"), notice->isEmpty() ? QStringLiteral("Token maintenance recovered") : *notice);
      emit authChanged();
    }
  });
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start();
}

void AppController::refreshIdentity(bool authorizeFirst) {
  if (!oauth_) {
    return;
  }
  const unsigned generation = ++authGeneration_;
  if (authorizeFirst) {
    authState_ = QStringLiteral("Waiting for browser");
    authDetail_ = QStringLiteral("Approve Omaroom in your browser.");
    emit authChanged();
  }

  identityLoading_ = true;
  emit meetingsChanged();
  const std::shared_ptr<zc::OAuthClient> oauth = oauth_;
  QPointer<AppController> guarded(this);
  std::thread([oauth, guarded, generation, authorizeFirst] {
    try {
      if (authorizeFirst) {
        oauth->authorize();
      }
      const zc::OAuthUser user = oauth->get_me();
      const QString displayName = fromUtf8(user.display_name);
      QMetaObject::invokeMethod(
          guarded.data(),
          [guarded, generation, displayName] {
            if (!guarded || generation != guarded->authGeneration_) {
              return;
            }
            guarded->authState_ = QStringLiteral("Signed in");
            guarded->signedInName_ = displayName;
            guarded->authDetail_.clear();
            guarded->tokenNotice_.clear();
            emit guarded->authChanged();
          },
          Qt::QueuedConnection);
    } catch (const std::exception& exception) {
      const QString detail = fromUtf8(exception.what());
      QMetaObject::invokeMethod(
          guarded.data(),
          [guarded, generation, authorizeFirst, detail] {
            if (!guarded || generation != guarded->authGeneration_) {
              return;
            }
            guarded->authState_ = QStringLiteral("Signed out");
            guarded->signedInName_.clear();

            guarded->authDetail_ = authorizeFirst ? detail : QString();
            emit guarded->authChanged();
          },
          Qt::QueuedConnection);
    }
  }).detach();
}

void AppController::refreshMeetings() {
  markGuiActivity("meeting-model-refresh");
  if (linkLaunch_ || authState_ != QStringLiteral("Signed in") || meetingsBusy_ || inMeeting()) return;
  QElapsedTimer loadTimer;
  loadTimer.start();
  meetingsBusy_ = true;
  meetingsDetail_.clear();
  emit meetingsChanged();
  const unsigned generation = ++meetingsGeneration_;
  if (useFake_ && !oauth_) {
    personalMeetingId_ = QStringLiteral("123456789");
    personalMeetingUrl_ = QStringLiteral("https://zoom.us/j/123456789?pwd=DemoPass");
    const auto now = QDateTime::currentDateTimeUtc();
    meetings_ = {{"123456789", "Design review", now.addSecs(900).toString(Qt::ISODate), "https://zoom.us/j/123456789?pwd=DemoPass", "DemoPass", true, 30},
                 {"987654321", "Team catch-up", now.addSecs(5400).toString(Qt::ISODate), "https://zoom.us/j/987654321?pwd=TeamPass", "TeamPass", false, 30}};
    // Deliberately unsorted, with repeated IDs for distinct recurring occurrences.
    for (int i = 11; i >= 2; --i) {
      meetings_.push_back({"123456789", QStringLiteral("Design review · occurrence %1").arg(i),
        now.addSecs(i * 7200).toString(Qt::ISODate), personalMeetingUrl_, "DemoPass", true, 30});
    }
    needsReconsent_ = false;
    meetingsBusy_ = false;
    log_.write(QStringLiteral("meetings"), QStringLiteral("Upcoming list loaded: count=%1 elapsed_ms=%2")
      .arg(meetings_.size()).arg(loadTimer.elapsed()));
    emit meetingsChanged();
    return;
  }
  const auto oauth = oauth_;
  struct Result {
    omaroom::MeetingCache cache;
    QString error;
    bool reconsent = false;
  };
  const auto result = std::make_shared<Result>();
  auto* worker = QThread::create([oauth, result] {
    try {
      const auto user = oauth->get_me();
      result->cache.pmi = fromUtf8(user.pmi);
      result->cache.personalUrl = fromUtf8(user.personal_meeting_url);
      const auto list = oauth->list_upcoming_meetings();
      result->reconsent = list.status == zc::UpcomingMeetingsStatus::NeedsReconsent;
      if (result->reconsent) result->error = QStringLiteral("Meeting access needs re-consent.");
      // /users/me/meetings lists this user's hosted meetings. Resolve fresh
      // ownership/status only when joining, not twice per row while listing.
      for (const auto& meeting : list.meetings)
        result->cache.entries.push_back({fromUtf8(meeting.id), fromUtf8(meeting.topic),
          fromUtf8(meeting.start_time), fromUtf8(meeting.join_url), fromUtf8(meeting.passcode), true, meeting.duration_min});
    } catch (const zc::OAuthNeedsReconsent& exception) {
      result->error = fromUtf8(exception.what());
      result->reconsent = true;
    } catch (const std::exception& exception) {
      result->error = fromUtf8(exception.what());
    }
  });
  // Receiver lifetime and queued delivery are managed by Qt; no worker touches
  // the controller, and closing it does not wait for an outstanding HTTP call.
  connect(worker, &QThread::finished, this, [this, result, generation, loadTimer] {
    markGuiActivity("meeting-model-update");
    if (generation != meetingsGeneration_) return;
    if (result->error.isEmpty()) {
      meetings_ = result->cache.entries;
      personalMeetingId_ = result->cache.pmi;
      personalMeetingUrl_ = result->cache.personalUrl;
      fileTask([cache = result->cache, log = logOwner_] {
        if (!omaroom::writeMeetingCache(cache))
          log->write(QStringLiteral("meetings"), QStringLiteral("Could not save private upcoming cache"));
      });
    }
    meetingsDetail_ = result->error;
    needsReconsent_ = result->reconsent;
    meetingsBusy_ = false;
    log_.write(QStringLiteral("meetings"),
      QStringLiteral("Upcoming list finished: count=%1 elapsed_ms=%2 status=%3")
        .arg(meetings_.size()).arg(loadTimer.elapsed())
        .arg(result->error.isEmpty() ? QStringLiteral("ok") : QStringLiteral("error")));
    emit meetingsChanged();
  }, Qt::QueuedConnection);
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start();
}

void AppController::startListedMeeting(const QString& id, const QString& name, bool muted, bool videoOff) {
  if (inMeeting() || authState_ != QStringLiteral("Signed in")) return;
  for (const auto& entry : meetings_) {
    if (entry.id != id) continue;
    meetingOwned_ = entry.owned;
    ownershipMeetingId_ = entry.id;
    join(entry.joinUrl.isEmpty() ? entry.id : entry.joinUrl, entry.passcode, name, muted, videoOff);
    return;
  }
}
void AppController::startPersonalMeeting(const QString& name, bool muted, bool videoOff) {
  if (personalMeetingId_.isEmpty() || inMeeting() || authState_ != QStringLiteral("Signed in")) return;
  meetingOwned_ = true;
  ownershipMeetingId_ = personalMeetingId_;
  // The profile URL can be a vanity /my/ URL; the PMI is authoritative.
  const auto parsed = parsedMeetingInput(personalMeetingUrl_);
  join(personalMeetingId_, parsed.value(QStringLiteral("passcode")).toString(), name, muted, videoOff);
  meetingJoinUrl_ = personalMeetingUrl_;
  emit meetingLinkChanged();
}
void AppController::startInstantMeeting(const QString& name, bool muted, bool videoOff) {
  if (meetingsBusy_ || inMeeting() || authState_ != QStringLiteral("Signed in")) return;
  if (useFake_) {
    meetingOwned_ = true;
    ownershipMeetingId_ = QStringLiteral("555666777");
    join(ownershipMeetingId_, QStringLiteral("InstantPass"), name, muted, videoOff);
    return;
  }
  meetingsBusy_ = true;
  creatingMeeting_ = true;
  meetingsDetail_.clear();
  emit meetingsChanged();
  const auto oauth = oauth_;
  const unsigned generation = ++meetingsGeneration_;
  QPointer<AppController> guarded(this);
  std::thread([oauth, guarded, generation, name, muted, videoOff] {
    QString id, url, passcode, error;
    bool reconsent = false;
    try {
      const auto meeting = oauth->create_instant_meeting("Omaroom instant meeting");
      id = fromUtf8(meeting.id);
      url = fromUtf8(meeting.join_url);
      passcode = fromUtf8(meeting.passcode);
    } catch (const zc::OAuthNeedsReconsent& exception) {
      error = fromUtf8(exception.what());
      reconsent = true;
    } catch (const std::exception& exception) { error = fromUtf8(exception.what()); }
    QMetaObject::invokeMethod(guarded.data(), [guarded, generation, id, url, passcode, error, reconsent, name, muted, videoOff] {
      if (!guarded || generation != guarded->meetingsGeneration_) return;
      guarded->meetingsBusy_ = false;
      guarded->creatingMeeting_ = false;
      guarded->meetingsDetail_ = error;
      guarded->needsReconsent_ = reconsent;
      emit guarded->meetingsChanged();
      if (error.isEmpty()) {
        guarded->createdMeetingId_ = id;
        guarded->join(url.isEmpty() ? id : url, passcode, name, muted, videoOff);
      }
    }, Qt::QueuedConnection);
  }).detach();
}

QString AppController::meetingJoinUrl() const {
  return omaroom::meetingLink(meetingId(), meetingPasscode_, meetingJoinUrl_);
}
bool AppController::copyMeetingLink() {
  const auto url = meetingJoinUrl();
  if (!inMeeting() || url.isEmpty()) return false;
  QGuiApplication::clipboard()->setText(url, QClipboard::Clipboard);
  emit linkCopied();
  return true;
}

void AppController::on_audio_level(zc::UserId id, float level) { on_audio_levels(id, level, level); }
void AppController::on_audio_levels(zc::UserId id, float level, float peak) {
  queueAudioLevels(id, level, peak, false);
}
void AppController::on_microphone_levels(zc::UserId id, float level, float peak, float heldPeakDbfs) {
  queueAudioLevels(id, level, peak, std::isfinite(heldPeakDbfs) && heldPeakDbfs > -3.0F);
}
void AppController::queueAudioLevels(zc::UserId id, float level, float peak, bool clipping) {
  const auto generation = eventGeneration_.load();
  const float normalized = std::isfinite(level) ? std::clamp(level, 0.0F, 1.0F) : 0.0F;
  const float normalizedPeak = std::isfinite(peak) ? std::clamp(peak, 0.0F, 1.0F) : 0.0F;
  QMetaObject::invokeMethod(this, [this, id, normalized, normalizedPeak, clipping, generation] {
    if (generation != eventGeneration_) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    // ID 0 is the input monitor before joining; mute does not gate its level.
    if (id == 0 || id == selfId_.load()) {
      audioLevelsDirty_ |= selfAudioLevel_ != normalized || selfAudioPeak_ != normalizedPeak || selfAudioClipping_ != clipping;
      selfAudioClipping_ = clipping;
      selfAudioLevel_ = normalized; selfAudioPeak_ = normalizedPeak;
      selfAudioLevelTime_ = now;
    }
    if (inMeeting()) {
      const auto key = id == 0 ? selfId_.load() : id;
      bool known = false;
      for (const auto& entry : participants_) {
        if (entry.toMap().value(QStringLiteral("id")).toUInt() == key) { known = true; break; }
      }
      if (known) {
        const auto textKey = QString::number(key);
        audioLevelsDirty_ |= audioLevels_.value(textKey, 0).toFloat() != normalized ||
                             audioPeaks_.value(textKey, 0).toFloat() != normalizedPeak;
        if (normalized > 0 || normalizedPeak > 0) {
          audioLevels_.insert(textKey, normalized);
          audioPeaks_.insert(textKey, normalizedPeak);
          audioLevelTimes_.insert(key, now);
        } else {
          audioLevels_.remove(textKey); audioPeaks_.remove(textKey);
          audioLevelTimes_.remove(key);
        }
      }
    }
    if ((audioLevelsDirty_ || selfAudioLevel_ > 0 || selfAudioPeak_ > 0 || selfAudioClipping_ || !audioLevelTimes_.isEmpty()) && !levelTimer_.isActive())
      levelTimer_.start();
  }, Qt::QueuedConnection);
}

void AppController::on_phase(const std::string& phase) {
  log_.phase(fromUtf8(phase));
  if (phase == "SDK authenticated (Ready)") QMetaObject::invokeMethod(this, [this] {
    sdkReady_ = true; sdkStarting_ = false;
    if (routePending_) {
      const auto zak = pendingZak_;
      enterMeeting(pendingRoute_, zak);
    }
  }, Qt::QueuedConnection);
}
void AppController::windowFirstFrame() {
  const auto stamp = omaroom::PhaseClock::instance().now();
  QMetaObject::invokeMethod(this, [this, stamp] {
    firstWindowFrame_ = stamp;
    if (!startup_ || startup_->loaded) log_.phase(QStringLiteral("window first frame shown"), stamp);
  }, Qt::QueuedConnection);
}
void AppController::meetingsListShown(QQuickWindow* window) {
  if (!window || meetingsFramePending_ || meetings_.empty() || inMeeting()) return;
  meetingsFramePending_ = true;
  connect(window, &QQuickWindow::frameSwapped, this, [this] {
    log_.phase(QStringLiteral("meetings list shown"));
  }, Qt::ConnectionType(Qt::DirectConnection | Qt::SingleShotConnection));
}

void AppController::setTellRoam(bool enabled) {
  if (tellRoam_ == enabled) return;
  tellRoam_ = enabled;
  saveSetting(QStringLiteral("presence/roam"), enabled);
  emit tellRoamChanged();
  updateRoamPresence();
}

void AppController::setStayAwakeInCalls(bool enabled) {
  if (stayAwakeInCalls_ == enabled) return;
  stayAwakeInCalls_ = enabled;
  saveSetting(QStringLiteral("presence/stayAwake"), enabled);
  emit stayAwakeInCallsChanged();
  updateStayAwake();
}

void AppController::updateStayAwake() {
  // Fake meetings never touch the desktop's idle state.
  if (stayAwake_) stayAwake_->set(stayAwakeInCalls_ && inMeeting());
}

void AppController::updateRoamPresence() {
  QString error;
  // Fake meetings (tests, soak, demos) are not Zoom meetings; never tell Roam.
  const bool want = tellRoam_ && inMeeting() && !useFake_;
  if (roam_.set(want, &error))
    log_.write(QStringLiteral("roam"), want ? QStringLiteral("meeting marker on: Roam sees a Zoom meeting")
                                            : QStringLiteral("meeting marker off"));
  else if (!error.isEmpty() && error != lastRoamError_) {
    lastRoamError_ = error;
    log_.write(QStringLiteral("roam"), QStringLiteral("marker unavailable: ") + error);
  }
}

void AppController::setJoinLinksImmediately(bool enabled) {
  if (joinLinksImmediately_ == enabled) return;
  joinLinksImmediately_ = enabled;
  if (!enabled && linkConnecting_) cancelLinkJoin();
  saveSetting(QStringLiteral("join/linksImmediately"), enabled);
  emit joinLinksImmediatelyChanged();
}

void AppController::launchLink(const QString& input) {
  const auto parsed = parsedMeetingInput(input);
  if (!input.contains("://") || !parsed.value(QStringLiteral("valid")).toBool()) return;
  linkParsed_ = omaroom::PhaseClock::instance().now();
  if (!startup_ || startup_->loaded) log_.phase(QStringLiteral("URL parsed"), linkParsed_);
  if (state_ == zc::MeetingState::Failed && !client_) return;
  linkLaunch_ = true;
  pendingLink_ = input;
  if (!joinLinksImmediately_) { pendingLink_.clear(); startBackgroundServices(); return; }
  linkConnecting_ = true;
  stateDetail_ = QStringLiteral("Preparing meeting link");
  emit meetingStateChanged();
  startBackgroundServices();
  tryLinkJoin();
}

void AppController::tryLinkJoin() {
  if (pendingLink_.isEmpty()) return;
  if (!omaroom::joinLinkImmediately(joinLinksImmediately_, true, authState_ == QStringLiteral("Signed in"))) return;
  if (!startupFinished_ || state_ == zc::MeetingState::Leaving || inMeeting()) return;
  const QString input = std::exchange(pendingLink_, {});
  join(input, {}, signedInName_.isEmpty() ? QStringLiteral("Omaroom") : signedInName_, true, true);
}

void AppController::cancelLinkJoin() {
  if (!linkConnecting_) return;
  pendingLink_.clear();
  linkConnecting_ = false;
  const bool backendJoining = client_ && meetingSubmitted_;
  resetMeeting(); // Invalidates pending ownership/ZAK completions.
  state_ = backendJoining ? zc::MeetingState::Leaving : zc::MeetingState::Idle;
  stateDetail_ = QStringLiteral("Link join canceled");
  emit meetingStateChanged();
  if (backendJoining) client_->leave();
}

void AppController::fileTask(std::function<void()> task) {
  if (fileTasks_) fileTasks_->post(std::move(task));
  else task(); // Synchronous injected test controllers retain deterministic IO.
}
void AppController::saveSetting(const QString& key, const QVariant& value) {
  fileTask([path = settingsPath(), key, value] {
    QSettings(path, QSettings::IniFormat).setValue(key, value);
  });
}

zc::MediaSettings startupMediaSettings(const QVariantMap& persisted) {
  QVariantMap values;
  for (auto it = mediaChoices().cbegin(); it != mediaChoices().cend(); ++it) {
    const int value = persisted.value("media/" + it.key(), it.value().first()).toInt();
    values[it.key()] = it.value().contains(value) ? value : it.value().first();
  }
  return mediaFromValues(values);
}

void AppController::on_audio_tx(const zc::AudioTxSample& sample) {
  const auto generation=eventGeneration_.load();
  QMetaObject::invokeMethod(this,[this,sample,generation] {
    if (generation!=eventGeneration_ || !inMeeting()) return;
    guiActivity_="audio-tx";
    const auto old=txSample_; const bool oldWarning=audioTxWarning();
    txSample_=sample;
    if (sample.verdict==zc::AudioTxVerdict::Sending) { txWarning_=false; txDismissed_=false; }
    if (sample.verdict==zc::AudioTxVerdict::NotReaching || sample.verdict==zc::AudioTxVerdict::NoAudio ||
        sample.verdict==zc::AudioTxVerdict::MuteMismatch) txWarning_=true;
    if (old.sdk_level!=sample.sdk_level || old.sdk_muted!=sample.sdk_muted ||
        old.join!=sample.join || old.verdict!=sample.verdict || oldWarning!=audioTxWarning()) emit audioTxChanged();
  },Qt::QueuedConnection);
}
void AppController::on_sdk_mic_test(int level,bool available) {
  QMetaObject::invokeMethod(this,[this,level,available] {
    const int next=available?level:-1;
    if (sdkMicTestLevel_!=next) { sdkMicTestLevel_=next; emit audioTxChanged(); }
  },Qt::QueuedConnection);
}
