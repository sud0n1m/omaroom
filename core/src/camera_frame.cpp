#include "camera_frame.h"
#include <algorithm>
#include <cmath>

namespace zc::detail {
namespace {
bool valid_size(unsigned w, unsigned h) { return w && h && w <= 8192 && h <= 8192 && !(w % 2) && !(h % 2); }
void resize_plane(const uint8_t* src, unsigned sw, unsigned sh, uint8_t* dst, unsigned dw, unsigned dh) {
  // Centre-aligned bilinear sampling. For exactly 2x reduction this averages
  // all four source pixels; no source borders are dropped or padded.
  for (unsigned y = 0; y < dh; ++y) {
    const double sy = std::clamp((y + 0.5) * sh / dh - 0.5, 0.0, double(sh - 1));
    const unsigned y0 = unsigned(sy), y1 = std::min(y0 + 1, sh - 1);
    const double fy = sy - y0;
    for (unsigned x = 0; x < dw; ++x) {
      const double sx = std::clamp((x + 0.5) * sw / dw - 0.5, 0.0, double(sw - 1));
      const unsigned x0 = unsigned(sx), x1 = std::min(x0 + 1, sw - 1);
      const double fx = sx - x0;
      const double top = src[size_t(y0) * sw + x0] * (1 - fx) + src[size_t(y0) * sw + x1] * fx;
      const double bottom = src[size_t(y1) * sw + x0] * (1 - fx) + src[size_t(y1) * sw + x1] * fx;
      dst[size_t(y) * dw + x] = uint8_t(std::lround(top * (1 - fy) + bottom * fy));
    }
  }
}
}
bool CameraFrame::set_size(unsigned width, unsigned height) {
  if (!valid_size(width, height)) { clear(); return false; }
  width_ = width; height_ = height; return true;
}
Frame CameraFrame::render(VideoSource& source, uint64_t index) {
  const auto sw = source.width(), sh = source.height();
  if (!ready() || !valid_size(sw, sh)) return {};
  const size_t source_pixels = size_t(sw) * sh, pixels = size_t(width_) * height_;
  native_.resize(source_pixels * 3 / 2); source.render(index, native_.data());
  const uint8_t* data = native_.data();
  if (sw != width_ || sh != height_) {
    scaled_.resize(pixels * 3 / 2);
    resize_plane(data, sw, sh, scaled_.data(), width_, height_);
    resize_plane(data + source_pixels, sw / 2, sh / 2, scaled_.data() + pixels, width_ / 2, height_ / 2);
    resize_plane(data + source_pixels * 5 / 4, sw / 2, sh / 2, scaled_.data() + pixels * 5 / 4, width_ / 2, height_ / 2);
    data = scaled_.data();
  }
  return {width_, height_, data, data + pixels, data + pixels * 5 / 4, width_, width_ / 2};
}
}  // namespace zc::detail
