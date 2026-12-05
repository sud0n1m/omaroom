#include "meetingcache.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
namespace omaroom {
namespace {
QString path() { return QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/omaroom/upcoming.json"; }
constexpr auto privateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
}
MeetingCache readMeetingCache() {
  QFile file(path());
  if (!file.exists() || !file.setPermissions(privateFile) || !file.open(QIODevice::ReadOnly) || file.size() > 1024*1024) return {};
  const auto root = QJsonDocument::fromJson(file.readAll()).object();
  if (root.value("version").toInt() != 1 || !root.value("meetings").isArray()) return {};
  MeetingCache result;
  result.pmi = root.value("pmi").toString();
  result.personalUrl = root.value("personalUrl").toString();
  for (const auto& value : root.value("meetings").toArray()) {
    if (!value.isObject()) return {};
    const auto o = value.toObject();
    if (o.value("id").toString().isEmpty()) return {};
    result.entries.push_back({o.value("id").toString(), o.value("topic").toString(), o.value("startTime").toString(),
      o.value("joinUrl").toString(), o.value("passcode").toString(), o.value("owned").toBool(), o.value("durationMin").toInt()});
  }
  return result;
}
bool writeMeetingCache(const MeetingCache& cache) {
  const auto filename = path();
  const auto dir = QFileInfo(filename).absolutePath();
  if (!QDir().mkpath(dir) || !QFile::setPermissions(dir, privateFile | QFileDevice::ExeOwner)) return false;
  QJsonArray entries;
  for (const auto& e : cache.entries) entries.append(QJsonObject{{"id",e.id},{"topic",e.topic},{"startTime",e.startTime},
    {"joinUrl",e.joinUrl},{"passcode",e.passcode},{"owned",e.owned},{"durationMin",e.durationMin}});
  const auto data = QJsonDocument(QJsonObject{{"version",1},{"pmi",cache.pmi},{"personalUrl",cache.personalUrl},{"meetings",entries}}).toJson(QJsonDocument::Compact);
  QSaveFile file(filename);
  file.setDirectWriteFallback(false);
  return file.open(QIODevice::WriteOnly) && file.setPermissions(privateFile) && file.write(data) == data.size() && file.commit();
}
void removeMeetingCache() { QFile::remove(path()); }
}
