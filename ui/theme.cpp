#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QThread>
#include <memory>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr int kDebounceMs = 150;

QString readText(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return {};
  }
  return QString::fromUtf8(file.readAll());
}

}  // namespace

Theme::Theme(QString stateDir, FontProvider fontProvider, QObject* parent, bool asyncLoad)
    : QObject(parent),
      stateDir_(std::move(stateDir)),
      fontProvider_(std::move(fontProvider)),
      palette_(omaroom::fallbackPalette()) {
  asyncLoad_ = asyncLoad;
  debounce_.setSingleShot(true);
  debounce_.setInterval(kDebounceMs);
  // `omarchy theme set` removes and replaces the theme directory, which
  // drops inotify watches; re-add every path before each re-read.
  connect(&debounce_, &QTimer::timeout, this, [this] {
    rewatch();
    reload();
  });
  const auto poke = [this] { debounce_.start(); };
  connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, poke);
  connect(&watcher_, &QFileSystemWatcher::fileChanged, this, poke);
  rewatch();
  reload();
}

QString Theme::defaultStateDir() {
  QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
  if (stateHome.isEmpty()) {
    stateHome = QDir::homePath() + QStringLiteral("/.local/state");
  }
  return stateHome + QStringLiteral("/omarchy/current");
}

QString Theme::omarchyFontCurrent() {
  QProcess process;
  process.start(QStringLiteral("omarchy"),
                {QStringLiteral("font"), QStringLiteral("current")},
                QIODevice::ReadOnly);
  if (!process.waitForStarted(500) || !process.waitForFinished(1000)) {
    process.kill();
    process.waitForFinished(200);
    return {};
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return {};
  }
  const QString family =
      QString::fromUtf8(process.readAllStandardOutput()).trimmed();
  return family.contains(u'\n') || family.size() > 128 ? QString() : family;
}

QStringList Theme::watchedPaths() const {
  return watcher_.files() + watcher_.directories();
}

QColor Theme::alpha(const QColor& color, qreal alpha) const {
  QColor result = color;
  result.setAlphaF(static_cast<float>(
      std::clamp(static_cast<double>(color.alphaF()) * alpha, 0.0, 1.0)));
  return result;
}

void Theme::reload() {
  if (asyncLoad_) {
    struct Result { omaroom::ThemePalette palette; QString name; };
    auto result = std::make_shared<Result>();
    const auto generation = ++loadGeneration_;
    auto* worker = QThread::create([result, directory = stateDir_, provider = fontProvider_] {
      result->palette = omaroom::resolvePalette(
          omaroom::parseToml(readText(directory + "/theme/colors.toml")),
          omaroom::parseToml(readText(directory + "/theme/shell.toml")), provider);
      result->name = readText(directory + "/theme.name").trimmed();
    });
    connect(worker, &QThread::finished, this, [this, result, generation] {
      if (generation != loadGeneration_ || (result->palette == palette_ && result->name == themeName_)) return;
      palette_ = result->palette; themeName_ = result->name; emit changed();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    return;
  }
  const QString themeDir = stateDir_ + QStringLiteral("/theme");
  const omaroom::TomlTable colors =
      omaroom::parseToml(readText(themeDir + QStringLiteral("/colors.toml")));
  const omaroom::TomlTable shell =
      omaroom::parseToml(readText(themeDir + QStringLiteral("/shell.toml")));
  const omaroom::ThemePalette next =
      omaroom::resolvePalette(colors, shell, fontProvider_);
  const QString name =
      readText(stateDir_ + QStringLiteral("/theme.name")).trimmed();
  if (next == palette_ && name == themeName_) {
    return;
  }
  palette_ = next;
  themeName_ = name;
  emit changed();
}

int Theme::scaled(double sizeAtBase12) const {
  return std::max(1, static_cast<int>(
                         std::lround(sizeAtBase12 * palette_.baseSize / 12.0)));
}

void Theme::rewatch() {
  const QStringList current = watchedPaths();
  if (!current.isEmpty()) {
    watcher_.removePaths(current);
  }
  const QString themeDir = stateDir_ + QStringLiteral("/theme");
  QStringList paths;
  for (const QString& path :
       {stateDir_, themeDir, themeDir + QStringLiteral("/colors.toml"),
        themeDir + QStringLiteral("/shell.toml"),
        stateDir_ + QStringLiteral("/theme.name")}) {
    if (QFileInfo::exists(path)) {
      paths.append(path);
    }
  }
  if (!paths.isEmpty()) {
    watcher_.addPaths(paths);
  }
}
