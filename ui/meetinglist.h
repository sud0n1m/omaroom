#pragma once
#include <QDateTime>
#include <QString>
#include <QVariantList>
#include <vector>

namespace omaroom {
struct MeetingEntry {
  QString id, topic, startTime, joinUrl, passcode;
  bool owned = false;
  int durationMin = 0;
};
QString relativeMeetingTime(const QDateTime& start, const QDateTime& now);
QVariantList meetingList(const std::vector<MeetingEntry>& meetings, const QDateTime& now, bool expanded = false);
}
