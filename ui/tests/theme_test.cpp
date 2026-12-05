#include "theme.h"
#include "themeparser.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using omaroom::parseColorLiteral;
using omaroom::parseToml;
using omaroom::resolveColorValue;
using omaroom::resolvePalette;
using omaroom::TomlTable;

namespace {

const QString kFixtures = QStringLiteral(OMAROOM_THEME_FIXTURES);

QString readFixture(const QString& relative) {
  QFile file(kFixtures + u'/' + relative);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    qFatal("missing fixture %s", qPrintable(relative));
  }
  return QString::fromUtf8(file.readAll());
}

QColor hex(const char* rgb) { return QColor(QString::fromLatin1(rgb)); }

QColor rgba(int r, int g, int b, int a) { return QColor(r, g, b, a); }

QString noFont() { return {}; }

void copyTree(const QString& from, const QString& to) {
  QDir().mkpath(to);
  const QDir source(from);
  for (const QFileInfo& entry :
       source.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
    const QString target = to + u'/' + entry.fileName();
    if (entry.isDir()) {
      copyTree(entry.filePath(), target);
    } else {
      QVERIFY(QFile::copy(entry.filePath(), target));
    }
  }
}

}  // namespace

class ThemeTest : public QObject {
  Q_OBJECT

 private slots:
  void parsesTomlSubset() {
    const TomlTable table = parseToml(
        u"# leading comment\n"
        u"mode = \"dark\"   # trailing comment\n"
        u"accent=\"#b59790\"\n"
        u"\n"
        u"[font]  # section comment\n"
        u"base-size = 12\n"
        u"scale = -1_000.5\n"
        u"# base-size = 99\n"
        u"[ \"quoted section\" ]\n"
        u"\"quoted key\" = 'literal # not a comment'\r\n"
        u"escaped = \"a\\\"b\"\n"
        u"enabled = true\n"
        u"broken = \"unterminated\n"
        u"junk = 12 trailing\n");
    QCOMPARE(table.value(QStringLiteral("mode")).toString(), u"dark");
    QCOMPARE(table.value(QStringLiteral("accent")).toString(), u"#b59790");
    QCOMPARE(table.value(QStringLiteral("font.base-size")).typeId(),
             QMetaType::Double);
    QCOMPARE(table.value(QStringLiteral("font.base-size")).toDouble(), 12.0);
    QCOMPARE(table.value(QStringLiteral("font.scale")).toDouble(), -1000.5);
    QCOMPARE(table.value(QStringLiteral("quoted section.quoted key")).toString(),
             u"literal # not a comment");
    QCOMPARE(table.value(QStringLiteral("quoted section.escaped")).toString(),
             u"a\"b");
    QVERIFY(!table.contains(QStringLiteral("quoted section.enabled")));
    QVERIFY(!table.contains(QStringLiteral("quoted section.broken")));
    QVERIFY(!table.contains(QStringLiteral("quoted section.junk")));
    QCOMPARE(table.size(), 6);
  }

  void parsesColorLiterals() {
    QCOMPARE(parseColorLiteral(u"#b59790"), hex("#b59790"));
    QCOMPARE(parseColorLiteral(u"#FAFCFB"), hex("#fafcfb"));
    QCOMPARE(parseColorLiteral(u"#abc"), hex("#aabbcc"));
    QCOMPARE(parseColorLiteral(u"#11223380"), rgba(0x11, 0x22, 0x33, 0x80));
    QCOMPARE(parseColorLiteral(u"rgba(584e51aa)"), rgba(0x58, 0x4e, 0x51, 0xaa));
    QCOMPARE(parseColorLiteral(u"rgb(584e51)"), hex("#584e51"));
    QCOMPARE(parseColorLiteral(u"0xee33ccff"), rgba(0x33, 0xcc, 0xff, 0xee));
    QCOMPARE(parseColorLiteral(u"rgba(10, 20, 30, 0.5)").red(), 10);
    QCOMPARE(parseColorLiteral(u"rgba(10, 20, 30, 0.5)").alpha(), 128);
    // Hyprland gradients resolve to their first stop.
    QCOMPARE(parseColorLiteral(u"rgba(8a8588ee) rgba(e2dddcee)"),
             rgba(0x8a, 0x85, 0x88, 0xee));
    QCOMPARE(parseColorLiteral(u"rgba(33ccffee) rgba(00ff99ee) 45deg"),
             rgba(0x33, 0xcc, 0xff, 0xee));
    QCOMPARE(parseColorLiteral(u"rgb(1, 2, 3) rgb(4, 5, 6) 90deg"),
             hex("#010203"));
    for (const char* bad : {"", "accent", "#12345", "#ggghhh", "rgba(12)",
                            "rgb(300, 0, 0)", "hsl(1, 2, 3)", "0x123"}) {
      QVERIFY2(!parseColorLiteral(QString::fromLatin1(bad)).isValid(), bad);
    }
  }

  void resolvesRolesAndReferences() {
    const TomlTable colors = parseToml(readFixture(
        QStringLiteral("last-horizon/theme/colors.toml")));
    const TomlTable shell = parseToml(readFixture(
        QStringLiteral("last-horizon/theme/shell.toml")));
    QCOMPARE(resolveColorValue(QStringLiteral("foreground"), colors, shell),
             hex("#FAFCFB"));
    QCOMPARE(resolveColorValue(QStringLiteral("accent"), colors, shell),
             hex("#b59790"));
    QCOMPARE(resolveColorValue(QStringLiteral("urgent"), colors, shell),
             hex("#c38b7b"));
    QCOMPARE(resolveColorValue(QStringLiteral("muted"), colors, shell),
             hex("#584e51"));
    QCOMPARE(resolveColorValue(QStringLiteral(" Background "), colors, shell),
             hex("#0c0b0c"));
    QCOMPARE(resolveColorValue(QStringLiteral("hyprland.active-border"), colors,
                               shell),
             rgba(0x8a, 0x85, 0x88, 0xee));
    QCOMPARE(resolveColorValue(QStringLiteral("popups.border"), colors, shell),
             rgba(0x8a, 0x85, 0x88, 0xee));
    QVERIFY(!resolveColorValue(QStringLiteral("nonsense"), colors, shell)
                 .isValid());
    const TomlTable loop = parseToml(u"[a]\nx = \"a.y\"\ny = \"a.x\"\n");
    QVERIFY(!resolveColorValue(QStringLiteral("a.x"), colors, loop).isValid());
  }

  void resolvesLastHorizonFixture() {
    const auto palette = resolvePalette(
        parseToml(readFixture(QStringLiteral("last-horizon/theme/colors.toml"))),
        parseToml(readFixture(QStringLiteral("last-horizon/theme/shell.toml"))),
        [] { return QStringLiteral("JetBrainsMono Nerd Font"); });
    // Reference values from docs/THEMING.md.
    QVERIFY(palette.dark);
    QCOMPARE(palette.background, hex("#0c0b0c"));
    QCOMPARE(palette.stage, hex("#090809"));
    QCOMPARE(palette.tile, hex("#060606"));
    QCOMPARE(palette.card, hex("#0c0b0c"));
    QCOMPARE(palette.foreground, hex("#FAFCFB"));
    QCOMPARE(palette.lightForeground, hex("#cfd3cd"));
    QCOMPARE(palette.brightForeground, hex("#e2dddc"));
    QCOMPARE(palette.darkForeground, hex("#584e51"));
    QCOMPARE(palette.muted, hex("#584e51"));
    QCOMPARE(palette.selection, hex("#584e51"));
    QCOMPARE(palette.accent, hex("#b59790"));
    QCOMPARE(palette.red, hex("#c38b7b"));
    QCOMPARE(palette.green, hex("#87a9b0"));
    QCOMPARE(palette.yellow, hex("#6B5E73"));
    QCOMPARE(palette.blue, hex("#b59790"));
    QCOMPARE(palette.cyan, hex("#a5a0b6"));
    QCOMPARE(palette.magenta, hex("#c4d8e2"));
    QCOMPARE(palette.focusEdge, rgba(0x8a, 0x85, 0x88, 0xee));
    QCOMPARE(palette.cardBorder.rgb(), hex("#FAFCFB").rgb());
    QCOMPARE(palette.cardBorder.alpha(), qRound(0.4 * 255));
    QCOMPARE(palette.controlFill.alpha(), qRound(0.04 * 255));
    QCOMPARE(palette.hoverFill.rgb(), hex("#FAFCFB").rgb());
    QCOMPARE(palette.hoverFill.alpha(), qRound(0.08 * 255));
    QCOMPARE(palette.hoverBorder.alpha(), qRound(0.25 * 255));
    QCOMPARE(palette.pressedFill.alpha(), qRound(0.22 * 255));
    QCOMPARE(palette.popupBackground, hex("#0c0b0c"));
    QCOMPARE(palette.baseSize, 12.0);
    QCOMPARE(palette.fontFamily, u"JetBrainsMono Nerd Font");
  }

  void tokyoNightWithoutShellUsesGeneratedDefaults() {
    const auto palette = resolvePalette(
        parseToml(readFixture(QStringLiteral("tokyo-night/theme/colors.toml"))),
        {}, noFont);
    QCOMPARE(palette.background, hex("#1a1b26"));
    QCOMPARE(palette.stage, hex("#13141c"));
    QCOMPARE(palette.tile, hex("#0e0e14"));
    QCOMPARE(palette.card, hex("#24283b"));
    QCOMPARE(palette.accent, hex("#7aa2f7"));
    QCOMPARE(palette.cardBorder.rgb(), hex("#a9b1d6").rgb());
    QCOMPARE(palette.cardBorder.alpha(), qRound(0.4 * 255));
    QCOMPARE(palette.popupBackground, hex("#1a1b26"));
    // No hyprland_active_border in this theme: keep the built-in edge.
    QCOMPARE(palette.focusEdge, omaroom::fallbackPalette().focusEdge);
    QCOMPARE(palette.fontFamily, u"JetBrainsMono Nerd Font");
  }

  void resolvesRenderedTokyoNightShell() {
    const TomlTable colors = parseToml(
        readFixture(QStringLiteral("tokyo-night/theme/colors.toml")));
    const TomlTable shell = parseToml(
        readFixture(QStringLiteral("tokyo-night/theme/shell.toml")));
    QCOMPARE(resolveColorValue(QStringLiteral("popups.border"), colors, shell),
             hex("#7aa2f7"));
    const auto palette = resolvePalette(colors, shell, noFont);
    QCOMPARE(palette.cardBorder.rgb(), hex("#a9b1d6").rgb());
    QCOMPARE(palette.foreground, hex("#a9b1d6"));
    QCOMPARE(palette.red, hex("#f7768e"));
    QCOMPARE(palette.baseSize, 12.0);
  }

  void fontPrecedence() {
    const TomlTable withFamily = parseToml(u"[font]\nfamily = \"Iosevka\"\n");
    QCOMPARE(resolvePalette({}, withFamily, [] { return QStringLiteral("X"); })
                 .fontFamily,
             u"Iosevka");
    QCOMPARE(resolvePalette({}, {}, [] { return QStringLiteral(" Hack \n"); })
                 .fontFamily,
             u"Hack");
    QCOMPARE(resolvePalette({}, {}, noFont).fontFamily,
             u"JetBrainsMono Nerd Font");
    QCOMPARE(resolvePalette({}, parseToml(u"[font]\nbase-size = 15\n"), noFont)
                 .baseSize,
             15.0);
    QCOMPARE(resolvePalette({}, parseToml(u"[font]\nbase-size = 0\n"), noFont)
                 .baseSize,
             12.0);
  }

  void missingFilesFallBack() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Theme theme(dir.path() + QStringLiteral("/absent"), noFont);
    QVERIFY(theme.palette() == omaroom::fallbackPalette());
    QCOMPARE(theme.background(), omaroom::fallbackPalette().background);
    QCOMPARE(theme.body(), 12);
  }

  void liveReloadSurvivesWholesaleReplacement() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString state = dir.path() + QStringLiteral("/current");
    copyTree(kFixtures + QStringLiteral("/last-horizon"), state);
    Theme theme(state, noFont);
    QCOMPARE(theme.themeName(), u"last-horizon");
    QCOMPARE(theme.accent(), hex("#b59790"));
    QCOMPARE(theme.title(), 14);
    QVERIFY(theme.watchedPaths().contains(state + QStringLiteral("/theme")));
    QSignalSpy spy(&theme, &Theme::changed);

    // Mimic `omarchy theme set`: build next/, remove theme/, move next/ in.
    const auto swapTo = [&](const QString& fixture) {
      const QString next = state + QStringLiteral("/next-theme");
      copyTree(kFixtures + u'/' + fixture + QStringLiteral("/theme"), next);
      QVERIFY(QDir(state + QStringLiteral("/theme")).removeRecursively());
      QVERIFY(QDir().rename(next, state + QStringLiteral("/theme")));
      QFile name(state + QStringLiteral("/theme.name"));
      QVERIFY(name.open(QIODevice::WriteOnly | QIODevice::Truncate));
      name.write(fixture.toUtf8() + '\n');
    };

    swapTo(QStringLiteral("tokyo-night"));
    QTRY_COMPARE_WITH_TIMEOUT(theme.accent(), hex("#7aa2f7"), 3000);
    QCOMPARE(theme.themeName(), u"tokyo-night");
    QCOMPARE(theme.background(), hex("#1a1b26"));
    // Debounced: one burst of filesystem events gives one change.
    QTest::qWait(400);
    QCOMPARE(spy.count(), 1);

    // Watches must have been re-added on the replacement directory.
    swapTo(QStringLiteral("last-horizon"));
    QTRY_COMPARE_WITH_TIMEOUT(theme.accent(), hex("#b59790"), 3000);
    QCOMPARE(theme.themeName(), u"last-horizon");
    QTest::qWait(400);
    QCOMPARE(spy.count(), 2);

    // An in-place edit of colors.toml is also picked up.
    QFile colors(state + QStringLiteral("/theme/colors.toml"));
    QVERIFY(colors.open(QIODevice::WriteOnly | QIODevice::Append));
    colors.write("\naccent = \"#123456\"\n");
    colors.close();
    QTRY_COMPARE_WITH_TIMEOUT(theme.accent(), hex("#123456"), 3000);
  }
};

QTEST_GUILESS_MAIN(ThemeTest)
#include "theme_test.moc"
