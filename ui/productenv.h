#pragma once
#include "../core/include/zc/product_compat.h"
#include <QString>
#include <QFileInfo>
#include <QStandardPaths>
namespace omaroom {
// Preserve existing preferences without moving configuration or credentials.
inline QString settingsPath() {
  const auto base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  const auto preferred = base + "/omaroom/settings.ini";
  const auto legacy = base + "/omazoom/settings.ini";
  return !QFileInfo::exists(preferred) && QFileInfo::exists(legacy) ? legacy : preferred;
}
inline QString environment(const char* name) { return QString::fromLocal8Bit(zc::product_env(name)); }
inline bool environmentIsSet(const char* name) { return zc::product_env(name) != nullptr; }
inline bool environmentIsEmpty(const char* name) { return environment(name).isEmpty(); }
inline int environmentInt(const char* name, bool* ok = nullptr) { return environment(name).toInt(ok); }
}
