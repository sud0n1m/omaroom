// Wayland screen capture through xdg-desktop-portal ScreenCast + PipeWire.
// SDK-free and Qt-free: GDBus talks to the portal on a private GLib context,
// libpipewire consumes the negotiated node on its own thread loop. The portal
// backend (xdg-desktop-portal-hyprland) shows its own source picker.
#pragma once
#include "zc/frame.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

typedef struct _GVariant GVariant;

namespace zc {

struct CaptureInfo {
  uint32_t width = 0, height = 0;     // negotiated stream size (frames crop to even)
  std::string format;                 // "BGRx", "BGRA", "RGBx", "RGBA" or "I420"
  uint32_t framerate_num = 0, framerate_den = 1;          // 0/1 = variable
  uint32_t max_framerate_num = 0, max_framerate_den = 1;  // 0/1 = not negotiated
  uint32_t node_id = 0;
  uint32_t source_type = 0;           // portal: 1 monitor, 2 window, 4 virtual
  std::string cursor_mode;            // "embedded" or "hidden"
  uint32_t frame_width = 0, frame_height = 0;  // delivered frame size (after any downscale)
};

// Callbacks arrive on capture threads (portal or PipeWire). They must return
// quickly, must not throw, and must not destroy the PortalCapture.
struct CaptureSink {
  virtual ~CaptureSink() = default;
  // Portal progress ("picker shown", ...). Never contains secrets.
  virtual void on_capture_status(const std::string& detail) { (void)detail; }
  // Every format (re)negotiation, before the frames that use it.
  virtual void on_capture_format(const CaptureInfo& info) { (void)info; }
  // I420 limited-range BT.601, contiguous: u == y + w*h, v == u + w*h/4,
  // y_stride == width, uv_stride == width/2. Valid only during the call.
  virtual void on_capture_frame(const Frame& frame) = 0;
  // Exactly once per started capture: user cancelled the picker, stopped the
  // share through the portal, the stream ended, stop() was called, or error.
  virtual void on_capture_stopped(const std::string& reason, bool error) = 0;
};

struct PortalCaptureOptions {
  unsigned max_fps = 15;   // requested from PipeWire and enforced by dropping
  bool allow_windows = true;
  // Fit within this box without upscaling; 0 disables that bound.
  uint32_t max_width = 1920, max_height = 1080;
  // Whole portal negotiation deadline; cancellation remains immediate.
  unsigned picker_timeout_seconds = 600;
};

class PortalCapture {
 public:
  explicit PortalCapture(CaptureSink& sink, PortalCaptureOptions options = {});
  ~PortalCapture();  // stops and joins; no callbacks after return
  PortalCapture(const PortalCapture&) = delete;
  PortalCapture& operator=(const PortalCapture&) = delete;
  void start();  // asynchronous and single-shot; the picker appears shortly
  void stop();   // asynchronous, idempotent, callable from any thread
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// SDK-free helpers, exposed for tests.
namespace capture_detail {
struct ShareSize { uint32_t width = 0, height = 0; };
ShareSize select_share_size(uint32_t width, uint32_t height, uint32_t max_width = 1920, uint32_t max_height = 1080);
// Strict environment/CLI parsing, 2..8192; invalid values throw before capture.
uint32_t parse_share_max_width(const std::string& value);
PortalCaptureOptions share_capture_options();  // applies ZC_SHARE_MAX_WIDTH
// Centre-aligned bilinear resize of contiguous I420; separate buffers, even sizes.
void resize_i420(const uint8_t* src, ShareSize input, uint8_t* dst, ShareSize output);
// /org/freedesktop/portal/desktop/request/SENDER/TOKEN, SENDER from ":1.42".
std::string request_path(const std::string& unique_name, const std::string& token);
struct StreamChoice { bool ok = false; uint32_t node_id = 0, source_type = 0; int32_t width = 0, height = 0; };
// Parses Start's a{sv} results ("streams" a(ua{sv})); takes the first stream.
StreamChoice parse_start_results(GVariant* results);
// Packed 4-byte RGB variants; alpha/padding is ignored. w and h must be even.
void rgbx_to_i420(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, bool bgr_order, uint8_t* dst);
// 2x box downscale fused with the conversion: output is (w/2)x(h/2), w and h
// multiples of 4. Luma averages 2x2 source pixels, chroma 4x4.
void rgbx_to_i420_half(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, bool bgr_order, uint8_t* dst);
// 2x box downscale of one 8-bit plane: out is (w/2)x(h/2), w and h even.
void halve_plane(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, uint8_t* dst);
void i420_to_rgb(const Frame& f, uint8_t* rgb);  // packed RGB24, for PPM dumps
// Drops frames arriving faster than max_fps (with 10% jitter slack).
class FrameThrottle {
 public:
  explicit FrameThrottle(unsigned max_fps) : period_us_(max_fps ? 1000000 / max_fps : 0) {}
  bool accept(int64_t now_us) {
    if (have_ && now_us - last_us_ < period_us_ * 9 / 10) return false;
    have_ = true; last_us_ = now_us; return true;
  }
 private:
  int64_t period_us_, last_us_ = 0; bool have_ = false;
};
}  // namespace capture_detail

}  // namespace zc
