#pragma once
#include "eventlog.h"
#include "zc/client.h"
#include "zc/oauth.h"
#include <QVariantMap>
#include <atomic>
#include <future>

zc::MediaSettings startupMediaSettings(const QVariantMap& persisted);
// Persisted microphone/speaker choice, pushed before SDK init so every join
// (including link joins that skip the join card) applies it; core queues it.
void applyAudioPreferences(zc::Client& client, const QVariantMap& persisted);

// Started before QGuiApplication. All credential/settings/log-file IO happens
// here, while Qt loads its platform plugins and constructs the first window.
struct AppStartup final : zc::ClientEvents {
  explicit AppStartup(bool fake);
  ~AppStartup() override;
  std::shared_ptr<EventLog> log = std::make_shared<EventLog>();
  QVariantMap settings;
  std::unique_ptr<zc::Client> client;
  std::shared_ptr<zc::OAuthClient> oauth;
  QString error;
  std::atomic<bool> loaded{false};
  zc::MeetingState state = zc::MeetingState::Idle;
  std::string detail;
  void on_state(zc::MeetingState s, const std::string& text) override { state = s; detail = text; }
  bool sdkReady = false;
  void on_phase(const std::string& phase) override {
    if (phase == "SDK authenticated (Ready)") sdkReady = true;
    log->phase(QString::fromStdString(phase));
  }
  void on_diagnostic(const std::string& text) override { log->write("sdk", QString::fromStdString(text)); }
  void on_error(const std::string& text) override { log->write("error", QString::fromStdString(text)); }
  void on_participants(const std::vector<zc::Participant>&) override {}
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool, const std::string&) override {}
 private:
  std::future<void> worker;
};
