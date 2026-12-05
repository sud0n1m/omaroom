#include "meetinglist.h"
#include <QVariantMap>
#include <algorithm>

namespace omaroom {
QString relativeMeetingTime(const QDateTime& start, const QDateTime& now) {
  if (!start.isValid()) return QStringLiteral("Any time");
  const auto seconds = now.secsTo(start);
  if (seconds > -60 && seconds < 60) return QStringLiteral("Now");
  const auto minutes = std::max<qint64>(1, qAbs(seconds) / 60);
  QString duration;
  if (minutes < 60) duration = QString::number(minutes) + QStringLiteral(" min");
  else if (minutes < 1440) duration = QString::number(minutes / 60) + QStringLiteral(" hr");
  else duration = QString::number(minutes / 1440) + QStringLiteral(" day") + (minutes >= 2880 ? QStringLiteral("s") : QString());
  return seconds >= 0 ? QStringLiteral("In ") + duration : duration + QStringLiteral(" ago");
}
QVariantList meetingList(const std::vector<MeetingEntry>& meetings, const QDateTime& now, bool expanded) {
  auto sorted = meetings;
  std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
    const auto left = QDateTime::fromString(a.startTime, Qt::ISODate);
    const auto right = QDateTime::fromString(b.startTime, Qt::ISODate);
    if (left.isValid() != right.isValid()) return left.isValid();
    return left < right;
  });
  QVariantList rows;
  for (const auto& meeting : sorted) {
    if (meeting.id.isEmpty()) continue;
    const auto start = QDateTime::fromString(meeting.startTime, Qt::ISODate);
    if (start.isValid() && start.addSecs(qint64(std::max(0, meeting.durationMin)) * 60) <= now) continue;
    if (!expanded && rows.size() == 5) break;
    rows.append(QVariantMap{{"id", meeting.id}, {"topic", meeting.topic.isEmpty() ? QStringLiteral("Untitled meeting") : meeting.topic},
      {"relativeTime", relativeMeetingTime(start, now)},
      {"absoluteTime", start.isValid() ? start.toLocalTime().toString("ddd, MMM d · HH:mm t") : QStringLiteral("Recurring · no fixed time")},
      {"joinUrl", meeting.joinUrl}, {"passcode", meeting.passcode}, {"owned", meeting.owned}});
  }
  return rows;
}
}
