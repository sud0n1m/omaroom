#include "../core/include/zc/product_compat.h"
#include "eventlog.h"
#include "crashlog.h"
#include "../tools/logformat.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QtLogging>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace {

std::atomic_bool migratedState{false};
std::mutex handlerMutex;
EventLog* activeLog = nullptr;
QtMessageHandler previousHandler = nullptr;
void qtMessage(QtMsgType type, const QMessageLogContext& context, const QString& message) {
  const std::lock_guard lock(handlerMutex);
  if (activeLog) {
    const QString category = type == QtWarningMsg ? QStringLiteral("warning") :
        (type == QtCriticalMsg || type == QtFatalMsg) ? QStringLiteral("error") : QStringLiteral("qt");
    activeLog->write(category, QString::fromUtf8(context.category ? context.category : "qt") +
        QStringLiteral(": ") + message);
  }
  // Preserve test/application warning observers, with the same redaction.
  if (previousHandler) previousHandler(type, context,
      QString::fromStdString(zc_log::redact(message.toStdString())));
}

QString systemError() { return QString::fromLocal8Bit(std::strerror(errno)); }

}  // namespace

QString EventLog::defaultPath() {
  QString base = qEnvironmentVariable("XDG_STATE_HOME");
  if (base.isEmpty() || !QDir::isAbsolutePath(base)) {
    base = QDir::homePath() + QStringLiteral("/.local/state");
  }
  return base + QStringLiteral("/omaroom/logs/omaroom-") +
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) + QStringLiteral(".log");
}

EventLog::~EventLog() {
  const std::lock_guard lock(handlerMutex);
  if (activeLog == this) {
    qInstallMessageHandler(previousHandler);
    activeLog = nullptr;
    omaroom::crashlog::uninstall();
  }
  if (writer_.joinable()) {
    { const std::lock_guard queueLock(mutex_); stopping_ = true; }
    wake_.notify_one(); writer_.join();
  }
  if (fd_ >= 0) ::close(fd_);
}

bool EventLog::open(const QString& path, QString* error) {
  const std::lock_guard lock(mutex_);
  const auto fail = [error](const QString& detail) {
    if (error) {
      *error = detail;
    }
    return false;
  };
  const QString directory = QFileInfo(path).absolutePath();
  // Path queries stay read-only; migrate only when opening a product session.
  const QFileInfo logDirectory(directory);
  if (logDirectory.fileName() == QStringLiteral("logs")) {
    const QFileInfo appDirectory(logDirectory.absolutePath());
    if (appDirectory.fileName() == QStringLiteral("omaroom")) {
      const auto parent = appDirectory.absolutePath();
      try {
        if (zc::migrate_product_dir(parent.toStdString())) migratedState = true;
      } catch (const std::filesystem::filesystem_error& e) {
        return fail(QStringLiteral("Cannot migrate legacy state: ") + QString::fromUtf8(e.what()));
      }
    }
  }
  if (!QDir().mkpath(directory)) {
    return fail(QStringLiteral("Cannot create ") + directory);
  }
  const QByteArray directoryName = QFile::encodeName(directory);
  if (::chmod(directoryName.constData(), S_IRWXU) != 0) {
    return fail(QStringLiteral("Cannot restrict ") + directory + QStringLiteral(": ") + systemError());
  }
  // Only prune our session files, never legacy logs or symlink targets.
  const auto cutoff = QDateTime::currentDateTime().addDays(-30);
  for (const auto& entry : QDir(directory).entryInfoList({QStringLiteral("omaroom-*.log")}, QDir::Files)) {
    if (!entry.isSymLink() && entry.lastModified() < cutoff) QFile::remove(entry.absoluteFilePath());
  }
  QString actualPath = path;
  QByteArray fileName = QFile::encodeName(actualPath);
  const bool session = QFileInfo(path).fileName().startsWith(QStringLiteral("omaroom-"));
  int fd = -1;
  for (unsigned collision = 0; ; ++collision) {
    if (collision) {
      actualPath = path.chopped(4) + QStringLiteral("-%1.log").arg(collision);
      fileName = QFile::encodeName(actualPath);
    }
    fd = ::open(fileName.constData(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW |
                (session ? O_EXCL : 0), S_IRUSR | S_IWUSR);
    if (fd >= 0 || !session || errno != EEXIST) break;
  }
  if (fd < 0) {
    return fail(QStringLiteral("Cannot open ") + path + QStringLiteral(": ") + systemError());
  }
  if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
    ::close(fd);
    return fail(QStringLiteral("Cannot restrict ") + path + QStringLiteral(": ") + systemError());
  }
  if (fd_ >= 0) {
    ::close(fd_);
  }
  fd_ = fd;
  path_ = actualPath;
  if (session) {
    const auto latest = QFile::encodeName(directory + QStringLiteral("/latest"));
    const auto temporary = fileName + ".latest";
    const auto target = QFile::encodeName(QFileInfo(actualPath).fileName());
    if (::symlink(target.constData(), temporary.constData()) != 0)
      return fail(QStringLiteral("Cannot create latest symlink: ") + systemError());
    if (::rename(temporary.constData(), latest.constData()) != 0) {
      ::unlink(temporary.constData());
      return fail(QStringLiteral("Cannot update latest symlink: ") + systemError());
    }
  }
  return true;
}

void EventLog::write(const QString& category, const QString& text) {
  // The controller's first app event identifies the selected backend, without
  // coupling the log to controller or Theme instances (including their tests).
  if (category == QStringLiteral("app") && text.startsWith(QStringLiteral("Omaroom starting"))) {
    QString base = qEnvironmentVariable("XDG_STATE_HOME");
    if (base.isEmpty() || !QDir::isAbsolutePath(base)) base = QDir::homePath() + QStringLiteral("/.local/state");
    QFile themeFile(base + QStringLiteral("/omarchy/current/theme.name"));
    const QString theme = themeFile.open(QIODevice::ReadOnly)
        ? QString::fromUtf8(themeFile.readAll()).trimmed() : QStringLiteral("built-in");
    {
      const std::lock_guard lock(handlerMutex);
      if (!activeLog) previousHandler = qInstallMessageHandler(qtMessage);
      activeLog = this;
      QDir crashDirectory(QFileInfo(path_).absolutePath());
      if (crashDirectory.dirName() == QStringLiteral("logs")) crashDirectory.cdUp();
      ::chmod(QFile::encodeName(crashDirectory.absolutePath()).constData(), S_IRWXU);
      omaroom::crashlog::install(path_.toStdString(), crashDirectory.absolutePath().toStdString());
    }
    if (migratedState.exchange(false)) write(QStringLiteral("migration"), QStringLiteral("Moved legacy state directory to omaroom"));
    write(QStringLiteral("session"), QString::fromStdString(zc_log::metadata(
        text.contains(QStringLiteral("fake backend")), theme.toStdString())));
  }
  const QString flattened = QString::fromStdString(zc_log::redact(text.toStdString()));
  const QByteArray line =
      (QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")) +
       QStringLiteral(" [") + category + QStringLiteral("] ") + flattened + QLatin1Char('\n'))
          .toUtf8();
  const std::lock_guard lock(mutex_);
  if (writer_.joinable()) {
    // Bound diagnostic overload without dropping the once-only phase records.
    if (lines_.size() >= 8192 && category != QStringLiteral("ttm")) { ++dropped_; return; }
    lines_.push_back(line);
    wake_.notify_one();
  } else writeLine(line);
}

void EventLog::writeLine(const QByteArray& line) {
  std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stderr);
  std::fflush(stderr);
  if (fd_ >= 0) {
    size_t offset = 0;
    while (offset < static_cast<size_t>(line.size())) {
      const auto written = ::write(fd_, line.constData() + offset, static_cast<size_t>(line.size()) - offset);
      if (written < 0 && errno == EINTR) continue;
      if (written <= 0) break;
      offset += static_cast<size_t>(written);
    }
  }
}

void EventLog::phase(const QString& name, omaroom::PhaseStamp stamp) {
  const std::lock_guard lock(phaseMutex_);
  if (phases_.contains(name)) return;
  phases_.insert(name);
  write(QStringLiteral("ttm"), omaroom::PhaseClock::instance().format(name, stamp));
}

void EventLog::enableAsync() {
  const std::lock_guard lock(mutex_);
  if (writer_.joinable()) return;
  writer_ = std::thread([this] {
    std::unique_lock queueLock(mutex_);
    while (true) {
      wake_.wait(queueLock, [this] { return stopping_ || !lines_.empty(); });
      if (lines_.empty() && stopping_) break;
      auto line = std::move(lines_.front()); lines_.pop_front(); writing_ = true;
      const auto dropped = std::exchange(dropped_, 0);
      queueLock.unlock();
      writeLine(line);
      if (dropped) writeLine((QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz") +
          QStringLiteral(" [log] dropped %1 diagnostic lines during overload\n").arg(dropped)).toUtf8());
      queueLock.lock();
      writing_ = false;
      if (lines_.empty()) drained_.notify_all();
    }
  });
}
void EventLog::flush() {
  std::unique_lock lock(mutex_);
  drained_.wait(lock, [this] { return lines_.empty() && !writing_; });
}
