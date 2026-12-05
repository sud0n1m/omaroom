#include "eventlog.h"
#include <QRegularExpression>
#include <thread>

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

class EventLogTest final : public QObject {
  Q_OBJECT

 private slots:
  void phaseFormatAndOnceOnlyAcrossThreads() {
    QTemporaryDir root;
    EventLog log;
    const auto path = root.path() + "/phase.log";
    QVERIFY(log.open(path));
    log.enableAsync();
    auto& clock = omaroom::PhaseClock::instance();
    const auto start = clock.start();
    clock.setLaunchEpoch(start.epochMs - 42);
    log.phase("process start", start);
    std::thread a([&] { for (int i = 0; i < 100; ++i) log.phase("audio connected", {123, start.epochMs + 123}); });
    std::thread b([&] { for (int i = 0; i < 100; ++i) log.phase("audio connected", {123, start.epochMs + 123}); });
    a.join(); b.join(); log.flush();
    QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto text = QString::fromUtf8(file.readAll());
    QCOMPARE(text.count("[ttm]"), 2);
    QVERIFY(text.contains("process_ms=0 launch_ms=42 epoch_ms="));
    QVERIFY(text.contains("process_ms=123 launch_ms=165 epoch_ms="));
    for (const auto& line : text.split('\n', Qt::SkipEmptyParts)) {
      QVERIFY(QDateTime::fromString(line.left(23), "yyyy-MM-dd HH:mm:ss.zzz").isValid());
      QVERIFY(QRegularExpression(R"(\[ttm\] process_ms=\d+ launch_ms=\d+ epoch_ms=\d+ phase=.+$)").match(line).hasMatch());
    }
    clock.setLaunchEpoch(start.epochMs);
  }
  void createsPrivateDirectoryAndFile() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString path = root.path() + QStringLiteral("/state/omaroom/omaroom.log");
    EventLog log;
    QString error;
    QVERIFY2(log.open(path, &error), qPrintable(error));
    log.write(QStringLiteral("state"), QStringLiteral("Connecting: Initializing\nand authenticating SDK"));

    const QFileInfo directory(root.path() + QStringLiteral("/state/omaroom"));
    QCOMPARE(directory.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup |
                                        QFile::ReadOther | QFile::WriteOther | QFile::ExeOther),
             QFile::Permissions());
    const QFileInfo file(path);
    QCOMPARE(file.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther |
                                   QFile::ExeUser | QFile::ExeGroup | QFile::ExeOther),
             QFile::Permissions());

    QFile contents(path);
    QVERIFY(contents.open(QIODevice::ReadOnly));
    const QString line = QString::fromUtf8(contents.readAll());
    QVERIFY(line.endsWith(QStringLiteral(" [state] Connecting: Initializing and authenticating SDK\n")));
    QVERIFY(line.count(QLatin1Char('\n')) == 1);
    QVERIFY(QDateTime::fromString(line.left(23), QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")).isValid());
  }

  void appendsAcrossOpens() {
    QTemporaryDir root;
    const QString path = root.path() + QStringLiteral("/omaroom.log");
    {
      EventLog log;
      QVERIFY(log.open(path));
      log.write(QStringLiteral("a"), QStringLiteral("one"));
    }
    EventLog log;
    QVERIFY(log.open(path));
    log.write(QStringLiteral("b"), QStringLiteral("two"));
    QFile contents(path);
    QVERIFY(contents.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(contents.readAll()).count(QLatin1Char('\n')), 2);
  }

  void sessionsRetentionMetadataAndRedaction() {
    QTemporaryDir root;
    const QString path = root.path() + QStringLiteral("/omaroom-20260926-120000.log");
    const QString old = root.path() + QStringLiteral("/omaroom-20200101-120000.log");
    QFile stale(old);
    QVERIFY(stale.open(QIODevice::WriteOnly));
    QVERIFY(stale.setFileTime(QDateTime::currentDateTime().addDays(-31), QFileDevice::FileModificationTime));
    stale.close();
    EventLog first;
    QVERIFY(first.open(path));
    QVERIFY(!QFile::exists(old));
    first.write(QStringLiteral("app"), QStringLiteral("Omaroom starting, fake backend"));
    first.write(QStringLiteral("join"), QStringLiteral("passcode=SUPERPRIVATE pwd=HIDDEN&zak=TOPSECRET password=\"two words\"\rnext"));
    qWarning("passcode=WARNINGSECRET synthetic warning");
    QFile contents(first.path());
    QVERIFY(contents.open(QIODevice::ReadOnly));
    const auto text = contents.readAll();
    QVERIFY(text.contains("[session] version="));
    QVERIFY(text.contains("backend=fake"));
    QVERIFY(!text.contains("SUPERPRIVATE"));
    QVERIFY(!text.contains("HIDDEN"));
    QVERIFY(!text.contains("TOPSECRET"));
    QVERIFY(!text.contains("WARNINGSECRET"));
    QVERIFY(text.contains("[warning] default: passcode=[redacted] synthetic warning"));
    QVERIFY(!text.contains("two words"));
    QVERIFY(!text.contains('\r'));
    EventLog second;
    QVERIFY(second.open(path));
    QVERIFY(second.path() != first.path());
    QCOMPARE(QFileInfo(root.path() + QStringLiteral("/latest")).symLinkTarget(), second.path());
    QVERIFY(QFile::exists(first.path()));
  }

  void defaultPathHonoursXdgStateHome() {
    qputenv("XDG_STATE_HOME", "/x/state");
    QVERIFY(EventLog::defaultPath().startsWith(QStringLiteral("/x/state/omaroom/logs/omaroom-")));
    qputenv("XDG_STATE_HOME", "relative");
    QVERIFY(EventLog::defaultPath().contains(QStringLiteral("/.local/state/omaroom/logs/omaroom-")));
    qunsetenv("XDG_STATE_HOME");
  }
};

QTEST_GUILESS_MAIN(EventLogTest)
#include "eventlog_test.moc"
