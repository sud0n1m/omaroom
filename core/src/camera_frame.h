// SDK-free frame preparation shared by the virtual camera and offline tests.
#pragma once
#include "zc/video_source.h"
#include <vector>

namespace zc::detail {
class CameraFrame {
 public:
  // A missing/invalid capability stops sending until a valid one arrives.
  bool set_size(unsigned width, unsigned height);
  bool ready() const { return width_ != 0; }
  void clear() { width_ = height_ = 0; }
  // Render once at the source size, resize the ENTIRE image to the negotiated
  // size, then supply contiguous I420. The returned view lives until next call.
  // Returns an empty view when unconfigured or the source size is invalid.
  Frame render(VideoSource& source, uint64_t index);
 private:
  unsigned width_ = 0, height_ = 0;
  std::vector<uint8_t> native_, scaled_;
};
}  // namespace zc::detail
