#include "productenv.h"
#include "startup.h"
#include "zc/auth.h"
#include <QSettings>
#include <QStandardPaths>
#include <QFile>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

namespace {
void consumeLaunchMarker() {
  // xdg-open may cross D-Bus/systemd and lose the environment. The trial tool
  // writes this private, one-shot timestamp under the user's runtime directory.
  const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
  if (runtime.isEmpty()) return;
  const auto path = QFile::encodeName(runtime + "/omaroom-launch-epoch-ms");
  const int fd = ::open(path.constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return;
  struct stat st{};
  if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == ::getuid() &&
      (st.st_mode & 077) == 0 && st.st_size > 0 && st.st_size < 32) {
    char data[32]{};
    const auto size = ::read(fd, data, sizeof(data)-1);
    ::unlink(path.constData());
    if (size > 0 && omaroom::environmentIsEmpty("OMAROOM_LAUNCH_EPOCH_MS"))
      omaroom::PhaseClock::instance().setLaunchEpoch(QByteArray(data, static_cast<int>(size)).trimmed().toLongLong());
  }
  ::close(fd);
}
}
AppStartup::AppStartup(bool fake) {
  worker = std::async(std::launch::async, [this, fake] {
    try {
      consumeLaunchMarker();
      QString logError;
      log->open(EventLog::defaultPath(), &logError);
      log->enableAsync();
      log->phase("process start", omaroom::PhaseClock::instance().start());
      log->write("app", fake ? "Omaroom starting, fake backend" : "Omaroom starting, Zoom SDK backend, SDK data dir ~/.zoomsdk/omaroom/");
      if (!logError.isEmpty()) log->write("log", logError);
      QSettings file(omaroom::settingsPath(), QSettings::IniFormat);
      for (const auto& key : file.allKeys()) settings[key] = file.value(key);
      if (fake) client = zc::make_fake_client({omaroom::environment("OMAROOM_FAKE_SCENARIO").toStdString()});
      else {
        const auto credentials = zc::load_credentials();
        zc::ZoomClientOptions options;
        options.sdk_data_dir = "omaroom";
        client = zc::make_zoom_client(credentials, options);
        oauth = std::make_shared<zc::OAuthClient>(credentials);
      }
      if (client) {
        client->set_events(this);
        client->set_media_settings(startupMediaSettings(settings));
        applyAudioPreferences(*client, settings);
        client->initialize_audio();
      }
    } catch (const std::exception& e) { error = QString::fromUtf8(e.what()); }
    loaded = true;
  });
}
AppStartup::~AppStartup() {
  if (worker.valid()) worker.wait();
  if (client) client->set_events(nullptr);
}

void applyAudioPreferences(zc::Client& client, const QVariantMap& persisted) {
  const auto mic = persisted.value(QStringLiteral("audio/microphone")).toString();
  const auto speaker = persisted.value(QStringLiteral("audio/speaker")).toString();
  if (!mic.isEmpty()) client.select_mic(mic.toStdString());
  if (!speaker.isEmpty()) client.select_speaker(speaker.toStdString());
}
