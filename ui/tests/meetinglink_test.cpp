#include "meetinglink.h"
#include <QtTest>
class MeetingLinkTest : public QObject {
  Q_OBJECT
 private slots:
  void links() {
    QCOMPARE(omaroom::meetingLink("123456789", ""), "https://zoom.us/j/123456789");
    QCOMPARE(omaroom::meetingLink("123456789", "a+b/c= &?#"), "https://zoom.us/j/123456789?pwd=a%2Bb%2Fc%3D%20%26%3F%23");
    QCOMPARE(omaroom::meetingLink("123456789", "raw", "https://us02web.zoom.us/j/123456789?pwd=Ab%2Bc%2F%3D&zak=never-copy#secret"), "https://us02web.zoom.us/j/123456789?pwd=Ab%2Bc%2F%3D");
    QCOMPARE(omaroom::meetingLink("123456789", "safe", "https://zoom.us.attacker.com/j/123456789?pwd=bad"), "https://zoom.us/j/123456789?pwd=safe");
    QCOMPARE(omaroom::meetingLink("123456789", "safe", "https://zoom.us/j/987654321?pwd=wrong"), "https://zoom.us/j/123456789?pwd=safe");
    QVERIFY(omaroom::meetingLink("bad", "secret").isEmpty());
  }
  void browserLinks() {
    QCOMPARE(omaroom::browserJoinLink("12345678901", ""), "https://app.zoom.us/wc/join/12345678901");
    QCOMPARE(omaroom::browserJoinLink("123456789", "a+b/c="), "https://app.zoom.us/wc/join/123456789?pwd=a%2Bb%2Fc%3D");
    QVERIFY(omaroom::browserJoinLink("123/../x", "").isEmpty());
  }
};
QTEST_GUILESS_MAIN(MeetingLinkTest)
#include "meetinglink_test.moc"
