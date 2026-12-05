// zc-bench-convert: offline BGRx->I420 cost, native vs fused 2x downscale.
// One core, synthetic frame, mean over N frames. No portal, no SDK.
#include "portal_capture.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

int main(int argc, char** argv) {
  const int frames = argc > 1 ? std::atoi(argv[1]) : 50;
  if (frames < 1) { std::fprintf(stderr, "usage: zc-bench-convert [frames=50]\n"); return 2; }
  const std::pair<uint32_t, uint32_t> sizes[] = {{2880, 1800}, {3840, 2160}, {6144, 3456}};
  for (auto [w, h] : sizes) {
    const size_t stride = size_t(w) * 4;
    std::vector<uint8_t> src(stride * h);
    uint32_t seed = 12345;
    for (auto& b : src) { seed = seed * 1664525u + 1013904223u; b = uint8_t(seed >> 24); }
    std::vector<uint8_t> full(size_t(w) * h * 3 / 2), half(size_t(w / 2) * (h / 2) * 3 / 2);
    auto time = [&](auto fn) {
      fn();  // warm caches and page in the destination
      const auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < frames; ++i) fn();
      return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
    };
    const double native = time([&] { zc::capture_detail::rgbx_to_i420(src.data(), stride, w, h, true, full.data()); });
    const double halved = time([&] { zc::capture_detail::rgbx_to_i420_half(src.data(), stride, w & ~3u, h & ~3u, true, half.data()); });
    std::printf("%ux%u: native %.2f ms/frame (%.0f%% of a core at 15 fps); 2x downscale -> %ux%u %.2f ms/frame (%.0f%%); %.2fx faster\n",
                w, h, native, native * 15 / 10, w / 2, h / 2, halved, halved * 15 / 10, native / halved);
    const auto output = zc::capture_detail::select_share_size(w, h, 1920, 1080);
    std::vector<uint8_t> capped(size_t(output.width) * output.height * 3 / 2);
    const bool halve = w / 2 >= output.width && h / 2 >= output.height;
    const auto input = zc::capture_detail::ShareSize{halve ? w / 2 : w, halve ? h / 2 : h};
    const auto& intermediate = halve ? half : full;
    const double resize = time([&] { zc::capture_detail::resize_i420(intermediate.data(), input, capped.data(), output); });
    std::printf("  capped %ux%u: resize %.3f ms; conversion + resize %.3f ms\n", output.width, output.height,
                resize, resize + (halve ? halved : native));
    volatile uint8_t sink = full[full.size() / 2] ^ half[half.size() / 2]; (void)sink;
  }
}
