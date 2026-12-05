#include "stayawake.h"
#include <QtTest>
#include <QTemporaryDir>

class StayAwakeTest : public QObject {
  Q_OBJECT
  QTemporaryDir dir_;
  QString state_, toggle_;
  QStringList log_;
  omaroom::StayAwake::Log logger() { return [this](const QString& m) { log_ << m; }; }
  QString read() { QFile f(state_); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString(); }
  void write(const QByteArray& content) { QFile f(state_); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate)); f.write(content); }
 private slots:
  void initTestCase() {
    QVERIFY(dir_.isValid());
    state_ = dir_.filePath("indicators/stay-awake");
    toggle_ = dir_.filePath("omarchy-toggle-idle");
    // Stand-in for the stock toggle: same file semantics, private path.
    QFile script(toggle_);
    QVERIFY(script.open(QIODevice::WriteOnly));
    script.write(QString("#!/bin/bash\ncase \"$1\" in stay-awake) mkdir -p '%1' && touch '%2';; allow-idle) rm -f '%2';; esac\n")
                     .arg(dir_.filePath("indicators"), state_).toUtf8());
    script.close();
    script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  }
  void init() { QFile::remove(state_); log_.clear(); }
  void onForCallThenOff() {
    omaroom::StayAwake awake(logger(), state_, toggle_);
    awake.set(true); awake.waitForIdle();
    QCOMPARE(read(), awake.token());
    awake.set(false); awake.waitForIdle();
    QVERIFY(!QFile::exists(state_));
  }
  void userStayAwakeIsLeftAlone() {
    write("");  // The user turned it on before the call.
    omaroom::StayAwake awake(logger(), state_, toggle_);
    awake.set(true); awake.waitForIdle();
    awake.set(false); awake.waitForIdle();
    QVERIFY(QFile::exists(state_));
    QCOMPARE(read(), QString());
  }
  void changedDuringCallStaysOn() {
    omaroom::StayAwake awake(logger(), state_, toggle_);
    awake.set(true); awake.waitForIdle();
    write("");  // Bar toggled off and on again during the call.
    awake.set(false); awake.waitForIdle();
    QVERIFY(QFile::exists(state_));
  }
  void turnedOffDuringCallIsNotReenabled() {
    omaroom::StayAwake awake(logger(), state_, toggle_);
    awake.set(true); awake.waitForIdle();
    QFile::remove(state_);
    awake.set(false); awake.waitForIdle();
    QVERIFY(!QFile::exists(state_));
  }
  void staleTokenFromCrashIsReleased() {
    write("omaroom:999999:1");  // No such process.
    omaroom::StayAwake awake(logger(), state_, toggle_);
    awake.recoverStale(); awake.waitForIdle();
    QVERIFY(!QFile::exists(state_));
  }
  void destructorReleases() {
    { omaroom::StayAwake awake(logger(), state_, toggle_); awake.set(true); awake.waitForIdle(); QVERIFY(QFile::exists(state_)); }
    QVERIFY(!QFile::exists(state_));
  }
};

QTEST_GUILESS_MAIN(StayAwakeTest)
#include "stayawake_test.moc"
