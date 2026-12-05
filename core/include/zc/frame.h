// Shared contract between core/ (SDK) and ui/ (renderer).
// Frames are I420 (YUV 4:2:0 planar), the format the Zoom SDK delivers
// (YUVRawDataI420). The producer owns the buffers only for the duration of
// the callback; sinks that need the data later must copy.
#pragma once
#include <cstdint>
#include <cstddef>

namespace zc {

struct Frame {
  uint32_t width = 0;
  uint32_t height = 0;
  const uint8_t* y = nullptr;
  const uint8_t* u = nullptr;
  const uint8_t* v = nullptr;
  size_t y_stride = 0;   // bytes per row of Y
  size_t uv_stride = 0;  // bytes per row of U and of V
  int rotation = 0;      // degrees clockwise: 0, 90, 180, 270
  int64_t timestamp_us = 0; // Local monotonic callback/capture time.
  uint64_t sender_timestamp_ms = 0; // SDK GetTimeStamp(), milliseconds; 0 = unavailable.
};

// Which stream a frame belongs to.
enum class StreamKind : uint8_t { Video, Share, Preview };

using UserId = uint32_t;  // Zoom participant id; 0 = self/preview

struct FrameSink {
  virtual ~FrameSink() = default;
  // Called from SDK or capture threads. Must return quickly; copy and hand off.
  virtual void on_frame(UserId user, StreamKind kind, const Frame& f) = 0;
  // Stream ended (user left, stopped video, share stopped).
  virtual void on_stream_end(UserId user, StreamKind kind) = 0;
};

}  // namespace zc
