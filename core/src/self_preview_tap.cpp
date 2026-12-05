#include "self_preview_tap.h"
#include <chrono>
#include <utility>

namespace zc::detail {

bool preprocess_frame(YUVProcessDataI420& data, int64_t timestamp_us, Frame& out) {
  const auto w = data.GetWidth(), h = data.GetHeight();
  if (!w || !h || w % 2 || h % 2) return false;
  auto* y = data.GetYBuffer(); auto* u = data.GetUBuffer(); auto* v = data.GetVBuffer();
  if (!y || !u || !v) return false;
  const auto ys = data.GetYStride(), us = data.GetUStride(), vs = data.GetVStride();
  // Frame carries one chroma stride; the SDK's U and V planes share it.
  if (ys < w || us < w / 2 || us != vs) return false;
  out = Frame{w, h, reinterpret_cast<const uint8_t*>(y), reinterpret_cast<const uint8_t*>(u),
              reinterpret_cast<const uint8_t*>(v), ys, us, static_cast<int>(data.GetRotation()), timestamp_us};
  return true;
}

SelfPreviewTap::SelfPreviewTap(Deliver deliver, SizeNote note)
    : deliver_(std::move(deliver)), note_(std::move(note)) {}

void SelfPreviewTap::enable(UserId user) {
  std::lock_guard lock(mutex_);
  last_size_ = 0;
  user_ = user;
}

void SelfPreviewTap::disable() {
  user_ = 0;
  std::lock_guard lock(mutex_);  // drain a callback that read a non-zero user
}

void SelfPreviewTap::onPreProcessRawData(YUVProcessDataI420* data) {
  if (!data || !user_.load()) return;
  std::lock_guard lock(mutex_);
  const auto user = user_.load();
  if (!user) return;
  Frame frame;
  const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  if (!preprocess_frame(*data, now, frame)) return;
  const uint64_t size = (uint64_t(frame.width) << 32) | frame.height;
  if (size != last_size_) { last_size_ = size; if (note_) note_(user, frame.width, frame.height); }
  ++delivered_;
  if (deliver_) deliver_(user, frame);
}

}  // namespace zc::detail
