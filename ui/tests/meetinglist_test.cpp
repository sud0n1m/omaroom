#include "meetinglist.h"
#include <QVariantMap>
#include <QtTest>

class MeetingListTest : public QObject {
  Q_OBJECT
 private slots:
  void relativeTime() {
    const auto now = QDateTime::fromString("2026-09-26T12:00:00Z", Qt::ISODate);
    QCOMPARE(omaroom::relativeMeetingTime({}, now), "Any time");
    QCOMPARE(omaroom::relativeMeetingTime(now.addSecs(59), now), "Now");
    QCOMPARE(omaroom::relativeMeetingTime(now.addSecs(60), now), "In 1 min");
    QCOMPARE(omaroom::relativeMeetingTime(now.addSecs(-60), now), "1 min ago");
    QCOMPARE(omaroom::relativeMeetingTime(now.addSecs(3600), now), "In 1 hr");
    QCOMPARE(omaroom::relativeMeetingTime(now.addDays(1), now), "In 1 day");
    QCOMPARE(omaroom::relativeMeetingTime(now.addDays(-2), now), "2 days ago");
    QCOMPARE(omaroom::relativeMeetingTime(QDateTime::fromString("2026-09-26T06:00:00-07:00", Qt::ISODate), now), "In 1 hr");
  }
  void sortLimitExpand() {
    const auto now = QDateTime::fromString("2026-09-26T12:00:00Z", Qt::ISODate);
    std::vector<omaroom::MeetingEntry> meetings;
    for (int i = 11; i >= 0; --i)
      meetings.push_back({"recurring", QString::number(i), now.addSecs(i * 3600).toString(Qt::ISODate), "", "", true, 30});
    meetings.push_back({"ended", "Ended", now.addSecs(-1800).toString(Qt::ISODate), "", "", true, 30});
    meetings.push_back({"ongoing", "Ongoing", "2026-09-26T04:45:00-07:00", "", "", true, 30});
    const auto folded = omaroom::meetingList(meetings, now);
    const auto expanded = omaroom::meetingList(meetings, now, true);
    QCOMPARE(folded.size(), 5);
    QCOMPARE(expanded.size(), 13);
    QCOMPARE(expanded.first().toMap()["id"].toString(), "ongoing");
    for (qsizetype i = 1; i < expanded.size(); ++i) {
      QCOMPARE(expanded[i].toMap()["id"].toString(), "recurring");
      QCOMPARE(expanded[i].toMap()["topic"].toString(), QString::number(i - 1));
    }
    QCOMPARE(folded, expanded.mid(0, 5));
    QCOMPARE(omaroom::meetingList(meetings, now, false), folded);
    QCOMPARE(omaroom::meetingList(meetings, now.addDays(1), true).size(), 0);
  }
  void model() {
    const auto now = QDateTime::fromString("2026-09-26T12:00:00Z", Qt::ISODate);
    QVERIFY(omaroom::meetingList({}, now).isEmpty());
    const auto rows = omaroom::meetingList({
      {"3", "Recurring", "", "", "", true},
      {"2", "Host", "2026-09-26T14:00:00Z", "https://zoom.us/j/222222222?pwd=encoded", "abc", true},
      {"1", "", "2026-09-26T13:00:00Z", "", "", false},
      {"", "Malformed", "", "", "", false}}, now);
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows[0].toMap()["id"].toString(), "1");
    QCOMPARE(rows[0].toMap()["topic"].toString(), "Untitled meeting");
    QCOMPARE(rows[0].toMap()["owned"].toBool(), false);
    QCOMPARE(rows[1].toMap()["relativeTime"].toString(), "In 2 hr");
    QVERIFY(rows[1].toMap()["owned"].toBool());
    QVERIFY(rows[1].toMap()["joinUrl"].toString().contains("pwd=encoded"));
    QCOMPARE(rows[2].toMap()["absoluteTime"].toString(), "Recurring · no fixed time");
  }
};
QTEST_GUILESS_MAIN(MeetingListTest)
#include "meetinglist_test.moc"
