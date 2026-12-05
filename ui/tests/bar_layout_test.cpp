#include <QFile>
#include <QJSEngine>
#include <QtTest>

class BarLayoutTest : public QObject {
  Q_OBJECT
 private slots:
  void measuredWidthsAndBoundaries() {
    QFile file(QStringLiteral(OMAROOM_UI_SOURCE "/BarLayout.js"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJSEngine engine;
    QVERIFY(!engine.evaluate(QString::fromUtf8(file.readAll())).isError());
    // Deliberately unequal widths: no item-specific assumptions in the selector.
    const auto result = engine.evaluate(R"(
      var items = [
        {essential: true, widths: [120, 70, 120, 100, 30]},
        {essential: false, widths: [190, 80, 190, 170, 40]},
        {essential: true, widths: [100, 70, 100, 80, 30]}
      ];
      var more = {widths: [110, 70, 110, 90, 30]};
      requiredWidths(items, more, 4);
    )");
    QVERIFY(!result.isError());
    const QList<int> expected{418, 228, 338, 278, 98};
    for (int i = 0; i < expected.size(); ++i)
      QCOMPARE(result.property(static_cast<quint32>(i)).toInt(), expected[i]);
    // Representative monotonic measured presentations, testing exact fit and 1px under.
    const auto widths = engine.evaluate("[1100, 720, 580, 420, 180]");
    auto select = engine.globalObject().property("select");
    for (int i = 0; i < 5; ++i) {
      const auto width = widths.property(static_cast<quint32>(i)).toInt();
      QCOMPARE(select.call({width, widths}).toInt(), i);
      QCOMPARE(select.call({width - 1, widths}).toInt(), qMin(i + 1, 4));
    }
    QCOMPARE(select.call({0, widths}).toInt(), 4);
    // Future overflow items participate in wide/medium, never the essentials total.
    const auto grown = engine.evaluate("items.push({essential:false,widths:[200,90,200,180,30]}); requiredWidths(items,more,4)");
    QCOMPARE(grown.property(0).toInt(), 622);
    QCOMPARE(grown.property(2).toInt(), 338);
    // The Mute caret is a joined segment: its width counts in every mode,
    // including the essentials-only and icon-only totals.
    const auto caret = engine.evaluate("items[0].secondary = 34; requiredWidths(items,more,4)");
    QCOMPARE(caret.property(0).toInt(), 622 + 34);
    QCOMPARE(caret.property(2).toInt(), 338 + 34);
    QCOMPARE(caret.property(4).toInt(), 98 + 34);
  }
};
QTEST_GUILESS_MAIN(BarLayoutTest)
#include "bar_layout_test.moc"
