#include "stayawake.h"

#include <QDir>
#include <QFile>
#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <signal.h>
#include <unistd.h>

namespace omaroom {
namespace {
QString procStart(qint64 pid) {
  QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
  if (!stat.open(QIODevice::ReadOnly)) return {};
  const QString text = QString::fromLatin1(stat.readAll());
  const auto fields = text.mid(text.lastIndexOf(')') + 2).split(' ');
  return fields.size() > 19 ? fields[19] : QString();  // starttime, as the stock script reads it
}
}

StayAwake::StayAwake(Log log, QString stateFile, QString toggleCommand)
    : log_(std::move(log)), stateFile_(std::move(stateFile)), command_(std::move(toggleCommand)) {
  if (stateFile_.isEmpty())
    stateFile_ = QDir::homePath() + QStringLiteral("/.local/state/omarchy/indicators/stay-awake");
  if (command_.isEmpty()) command_ = QStandardPaths::findExecutable(QStringLiteral("omarchy-toggle-idle"));
  token_ = QStringLiteral("omaroom:%1:%2").arg(QCoreApplication::applicationPid()).arg(procStart(QCoreApplication::applicationPid()));
  pool_.setMaxThreadCount(1);
}

StayAwake::~StayAwake() {
  pool_.waitForDone();
  if (held_) release();  // Synchronous on shutdown; the pool is drained.
}

void StayAwake::waitForIdle() { pool_.waitForDone(); }

void StayAwake::set(bool active) {
  if (active == wanted_) return;
  wanted_ = active;
  pool_.start([this, active] { active ? acquire() : release(); });
}

void StayAwake::recoverStale() {
  pool_.start([this] {
    bool exists = false;
    const QString content = readState(&exists).trimmed();
    if (!exists || !content.startsWith(QStringLiteral("omaroom:"))) return;
    const auto parts = content.split(':');
    const qint64 pid = parts.value(1).toLongLong();
    const bool alive = pid > 0 && ::kill(pid_t(pid), 0) == 0 && procStart(pid) == parts.value(2);
    if (alive || content == token_) return;
    if (runToggle("allow-idle")) log_(QStringLiteral("released Stay awake left on by an earlier Omaroom (pid %1)").arg(pid));
  });
}

QString StayAwake::readState(bool* exists) const {
  QFile file(stateFile_);
  *exists = file.exists();
  return *exists && file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

bool StayAwake::runToggle(const char* arg) {
  if (command_.isEmpty()) { log_(QStringLiteral("omarchy-toggle-idle not found; Stay awake unchanged")); return false; }
  QProcess process;
  process.start(command_, {QString::fromLatin1(arg)});
  if (!process.waitForFinished(5000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    process.kill();
    log_(QStringLiteral("omarchy-toggle-idle %1 failed").arg(QString::fromLatin1(arg)));
    return false;
  }
  return true;
}

void StayAwake::acquire() {
  if (held_) return;
  bool exists = false;
  readState(&exists);
  if (exists) { log_(QStringLiteral("Stay awake already on; leaving it to its owner")); return; }
  if (!runToggle("stay-awake")) return;
  QFile file(stateFile_);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { log_(QStringLiteral("cannot record Stay awake owner")); return; }
  file.write(token_.toUtf8());
  file.close();
  held_ = true;
  log_(QStringLiteral("Stay awake on for the call"));
}

void StayAwake::release() {
  if (!held_) return;
  held_ = false;
  bool exists = false;
  const QString content = readState(&exists).trimmed();
  if (!exists) { log_(QStringLiteral("Stay awake was already turned off")); return; }
  if (content != token_) { log_(QStringLiteral("Stay awake was changed during the call; leaving it on")); return; }
  if (runToggle("allow-idle")) log_(QStringLiteral("Stay awake off after the call"));
}

}  // namespace omaroom
