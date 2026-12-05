#pragma once
#include "zc/product_compat.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace zc {
// Nearest supported 16:9 resolution to the fitted image's physical height.
// Ties choose the smaller stream. Hints do not guarantee the delivered size.
constexpr uint32_t legacy_video_resolution(uint32_t width, uint32_t height) {
  const auto fitted = std::min<uint64_t>(height, uint64_t(width) * 9 / 16);
  uint32_t best = 90;
  for (const uint32_t candidate : {180U, 360U, 720U, 1080U}) {
    const auto distance = [fitted](uint32_t value) {
      return fitted > value ? fitted - value : value - fitted;
    };
    if (distance(candidate) < distance(best)) best = candidate;
  }
  return best;
}
// One switch for the parent's same-build A/B; never used by send settings.
inline bool receive_optimization() {
  const char* control=zc::product_env("OMAROOM_RECEIVE_CONTROL");
  return !control || std::string_view(control)!="1";
}
// Preserve the existing nearest fitted device-pixel class: 1500x800 -> 720p.
// A larger class cannot add detail to a 720p sender. Avoid introducing quality
// increases as a performance change. Hold downgrades within 10% of the next
// class boundary; the controller also debounces layout changes for 250 ms.
constexpr uint32_t tile_video_resolution(uint32_t width, uint32_t height, uint32_t current=0) {
  const auto fitted=std::min<uint64_t>(height,uint64_t(width)*9/16);
  const auto chosen=legacy_video_resolution(width,height);
  if (current && chosen<current) {
    const auto next=chosen==90?180U:chosen==180?360U:chosen==360?720U:1080U;
    const auto boundary=(chosen+next)/2;
    if (current==next && fitted*10>uint64_t(boundary)*9) return current;
  }
  return chosen;
}

constexpr uint32_t video_resolution(uint32_t width, uint32_t height) {
  return legacy_video_resolution(width,height);
}
} // namespace zc
