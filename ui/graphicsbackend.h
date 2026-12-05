#pragma once
#include "productenv.h"
#include <QSettings>

namespace omaroom {
inline QString graphicsPreference(QString value) {
  return QStringList{"auto", "vulkan", "opengl"}.contains(value) ? value : QStringLiteral("vulkan");
}
struct GraphicsSelection { QString backend, source; };
// auto follows the application's preferred backend, currently Vulkan.
inline GraphicsSelection selectGraphicsBackend() {
  QSettings settings(settingsPath(), QSettings::IniFormat);
  if (qEnvironmentVariableIsSet("QSG_RHI_BACKEND"))
    return {qEnvironmentVariable("QSG_RHI_BACKEND"), "env"};
  return {graphicsPreference(settings.value("media/graphicsBackend", "vulkan").toString()) == "opengl" ? "opengl" : "vulkan",
          settings.contains("media/graphicsBackend") ? "setting" : "default"};
}
inline QString fallbackGraphicsBackend(const QString& backend, bool initialized, bool retried) {
  if (initialized || retried) return {};
  if (backend == "vulkan") return "opengl";
  if (backend == "opengl") return "vulkan";
  return {};
}
inline QString renderLogLine(const QString& backend, const QString& source, QString gpu) {
  gpu.replace('\n', ' '); gpu.replace('\r', ' ');
  return QString("backend=%1 source=%2 loop=basic gpu=%3").arg(backend, source, gpu);
}
}
