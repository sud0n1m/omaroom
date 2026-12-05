// Outgoing raw video: a virtual camera or a share without the portal.
#pragma once
#include "zc/frame.h"

#include <cstdint>
#include <memory>

namespace zc {

// render() runs on a core sender thread, once per frame actually handed to the
// SDK (or to the fake). It writes width*height*3/2 contiguous limited-range
// BT.601 I420 bytes (Y, then U, then V). Must be quick and must not throw.
struct VideoSource {
  virtual ~VideoSource() = default;
  virtual uint32_t width() const = 0;   // even
  virtual uint32_t height() const = 0;  // even
  virtual unsigned fps() const = 0;     // 1..60
  virtual void render(uint64_t index, uint8_t* i420) = 0;
};

// Moving test pattern: diagonal luma ramp, colour bars, a sweeping white bar,
// a once-per-second progress bar, and the frame index (mod 65536) burned in as
// two rows of eight black/white blocks, with sync and CRC-8 rows. Cells are
// 80x40 at 640x360; the decoder samples scaled interiors and checks the CRC.
// Even sizes >=64x36 are supported; the wire pattern replaces the old strip.
std::shared_ptr<VideoSource> make_test_pattern(uint32_t width, uint32_t height, unsigned fps);
// Raw I420 clip (width*height*3/2 bytes per frame, e.g. from
// `ffmpeg ... -pix_fmt yuv420p -f rawvideo`), looped forever. Loads the whole
// file; throws std::invalid_argument on a bad size or an unreadable file.
std::shared_ptr<VideoSource> make_i420_clip(const char* path, uint32_t width, uint32_t height, unsigned fps);
// Reads the burned-in counter from any received frame; -1 when not a pattern.
int decode_test_pattern(const Frame& frame);

}  // namespace zc
