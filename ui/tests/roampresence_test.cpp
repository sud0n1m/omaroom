#include "roampresence.h"
#include <QtTest>
#include <cstdlib>

class RoamPresenceTest : public QObject {
  Q_OBJECT
 private slots:
  void noDisplayIsUnavailableNotFatal() {
    unsetenv("DISPLAY");
    omaroom::RoamPresence roam;
    QString error;
    QVERIFY(!roam.set(true, &error));
    QVERIFY(!roam.active());
    QVERIFY(error.contains("DISPLAY"));
    QVERIFY(!roam.set(false));  // Already off: no change.
  }
};

QTEST_GUILESS_MAIN(RoamPresenceTest)
#include "roampresence_test.moc"
