#pragma once

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <array>
#include <algorithm>

namespace omaroom {
struct VideoFit {
  QRectF rect;
  // Texture coordinates for the triangle strip: TL, BL, TR, BR.
  std::array<QPointF, 4> uv;
};

inline VideoFit fitVideo(const QRectF& bounds, QSizeF source, int rotation) {
  rotation = (rotation % 360 + 360) % 360;
  const int turns = rotation / 90;
  if (turns % 2) source.transpose();
  VideoFit fit;
  if (source.isEmpty() || bounds.isEmpty()) return fit;
  const qreal scale = std::min(bounds.width() / source.width(),
                               bounds.height() / source.height());
  const QSizeF size = source * scale;
  fit.rect = QRectF(bounds.center() - QPointF(size.width(), size.height()) / 2, size);
  const std::array<QPointF, 4> corners = {QPointF(0, 0), QPointF(0, 1),
                                         QPointF(1, 0), QPointF(1, 1)};
  for (size_t i = 0; i < corners.size(); ++i) {
    QPointF uv = corners[i];
    for (int turn = 0; turn < turns; ++turn) uv = QPointF(uv.y(), 1 - uv.x());
    fit.uv[i] = uv;
  }
  return fit;
}
}  // namespace omaroom
