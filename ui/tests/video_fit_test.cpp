#include "videofit.h"
#include <QtTest>

class VideoFitTest : public QObject {
  Q_OBJECT
 private slots:
  void fit() {
    const QRectF tile(10, 20, 400, 800);
    QCOMPARE(omaroom::fitVideo(tile, {320, 180}, 0).rect, QRectF(10, 307.5, 400, 225));
    QCOMPARE(omaroom::fitVideo({0, 0, 800, 400}, {320, 180}, 0).rect,
             QRectF((800 - 400 * 16.0 / 9) / 2, 0, 400 * 16.0 / 9, 400));
    // Recompute for every frame: resolution/aspect and tile changes need no reset.
    QCOMPARE(omaroom::fitVideo(tile, {640, 360}, 0).rect,
             omaroom::fitVideo(tile, {320, 180}, 0).rect);
    QCOMPARE(omaroom::fitVideo(tile, {200, 200}, 0).rect, QRectF(10, 220, 400, 400));
    QVERIFY(omaroom::fitVideo(tile, {}, 0).rect.isEmpty());
    QVERIFY(omaroom::fitVideo({}, {320, 180}, 0).rect.isEmpty());
  }
  void rotation() {
    const QRectF tile(0, 0, 400, 800);
    const auto a = omaroom::fitVideo(tile, {320, 180}, 90);
    QCOMPARE(a.rect.size(), QSizeF(400, 400 * 16.0 / 9));
    QCOMPARE(a.rect.center(), tile.center());
    QCOMPARE(a.uv[0], QPointF(0, 1));
    QCOMPARE(a.uv[3], QPointF(1, 0));
    const auto b = omaroom::fitVideo(tile, {320, 180}, 180);
    QCOMPARE(b.rect, omaroom::fitVideo(tile, {320, 180}, 0).rect);
    QCOMPARE(b.uv[0], QPointF(1, 1));
    const auto c = omaroom::fitVideo(tile, {320, 180}, 270);
    QCOMPARE(c.rect, a.rect);
    QCOMPARE(c.uv[0], QPointF(1, 0));
    QCOMPARE(c.uv, omaroom::fitVideo(tile, {320, 180}, -90).uv);
  }
};
QTEST_APPLESS_MAIN(VideoFitTest)
#include "video_fit_test.moc"
