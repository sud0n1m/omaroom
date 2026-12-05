#include "zc/video_source.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace zc {
namespace {
// Four rows of eight cells: sync, counter high byte, low byte, CRC-8/ATM.
// At 640x360 every cell is 80x40; at 320x180 it is still 40x20.
constexpr unsigned kColumns = 8, kRows = 4;
constexpr uint8_t kSync = 0xd3, kBlack = 16, kWhite = 235;
uint8_t counter_crc(uint16_t counter) {
  uint8_t crc = 0;
  for (unsigned shift : {8u, 0u}) {
    crc ^= uint8_t(counter >> shift);
    for (int bit = 0; bit < 8; ++bit) crc = uint8_t((crc << 1) ^ ((crc & 0x80) ? 0x07 : 0));
  }
  return crc;
}
class TestPattern final : public VideoSource {
 public:
  TestPattern(uint32_t w, uint32_t h, unsigned fps) : w_(w), h_(h), fps_(fps) {}
  uint32_t width() const override { return w_; }
  uint32_t height() const override { return h_; }
  unsigned fps() const override { return fps_; }
  void render(uint64_t index, uint8_t* out) override {
    uint8_t* Y = out; uint8_t* U = Y + size_t(w_) * h_; uint8_t* V = U + size_t(w_ / 2) * (h_ / 2);
    const uint32_t band = h_ / 9, top = h_ - kRows * band;
    const std::array<uint8_t, kRows> bytes{kSync, uint8_t(index >> 8), uint8_t(index), counter_crc(uint16_t(index))};
    const uint32_t sweep = uint32_t((index * 8) % w_), sweep_w = std::max<uint32_t>(w_ / 40, 2);
    const uint32_t progress_y = top - band / 2, progress_len = uint32_t(uint64_t(w_) * (index % fps_ + 1) / fps_);
    for (uint32_t y = 0; y < h_; ++y) {
      uint8_t* row = Y + size_t(y) * w_;
      if (y >= top) {
        const uint8_t byte = bytes[(y - top) / band];
        for (uint32_t x = 0; x < w_; ++x) row[x] = (byte >> (7 - x * kColumns / w_)) & 1 ? kWhite : kBlack;
        continue;
      }
      for (uint32_t x = 0; x < w_; ++x) row[x] = uint8_t(32 + (x + y + index * 4) % 160);
      if (y >= progress_y) { std::fill_n(row, progress_len, kWhite); std::fill(row + progress_len, row + w_, kBlack); }
      else if (sweep + sweep_w <= w_) std::fill_n(row + sweep, sweep_w, kWhite);
    }
    constexpr uint8_t us[] = {128, 16, 166, 54, 202, 90, 240, 128};
    constexpr uint8_t vs[] = {128, 146, 16, 34, 222, 240, 110, 128};
    for (uint32_t y = 0; y < h_ / 2; ++y)
      for (uint32_t x = 0; x < w_ / 2; ++x) {
        const bool neutral = y * 2 >= progress_y;
        const auto bar = (x * 2 * 8 / w_) % 8;
        U[size_t(y) * (w_ / 2) + x] = neutral ? 128 : us[bar];
        V[size_t(y) * (w_ / 2) + x] = neutral ? 128 : vs[bar];
      }
  }
 private:
  uint32_t w_, h_; unsigned fps_;
};
}
std::shared_ptr<VideoSource> make_test_pattern(uint32_t width, uint32_t height, unsigned fps) {
  if (width < 64 || height < 36 || width % 2 || height % 2 || fps < 1 || fps > 60)
    throw std::invalid_argument("Test pattern needs even size >= 64x36 and 1..60 fps");
  return std::make_shared<TestPattern>(width, height, fps);
}
namespace {
class I420Clip final : public VideoSource {
 public:
  I420Clip(std::vector<uint8_t> bytes, uint32_t w, uint32_t h, unsigned fps)
    : bytes_(std::move(bytes)), w_(w), h_(h), fps_(fps), frame_(size_t(w) * h * 3 / 2) {
    frames_ = bytes_.size() / frame_;
  }
  uint32_t width() const override { return w_; }
  uint32_t height() const override { return h_; }
  unsigned fps() const override { return fps_; }
  void render(uint64_t index, uint8_t* out) override {
    std::memcpy(out, bytes_.data() + frame_ * (index % frames_), frame_);
  }
 private:
  std::vector<uint8_t> bytes_; uint32_t w_, h_; unsigned fps_; size_t frame_, frames_;
};
}
std::shared_ptr<VideoSource> make_i420_clip(const char* path, uint32_t width, uint32_t height, unsigned fps) {
  if (width < 64 || height < 36 || width % 2 || height % 2 || fps < 1 || fps > 60)
    throw std::invalid_argument("I420 clip needs even size >= 64x36 and 1..60 fps");
  std::ifstream in(path, std::ios::binary);
  std::vector<uint8_t> bytes;
  if (in) bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  const size_t frame = size_t(width) * height * 3 / 2;
  if (!in || bytes.size() < frame)
    throw std::invalid_argument(std::string("I420 clip unreadable or shorter than one frame: ") + path);
  return std::make_shared<I420Clip>(std::move(bytes), width, height, fps);
}
int decode_test_pattern(const Frame& f) {
  if (!f.y || f.width < 64 || f.height < 36 || f.y_stride < f.width) return -1;
  const uint32_t band = f.height / 9, top = f.height - kRows * band;
  std::array<double, kRows * kColumns> means{};
  // Sample cell interiors, avoiding scaling/JPEG ringing at block boundaries.
  auto pixels = [&](unsigned cell, auto sample) {
    const unsigned row = cell / kColumns, col = cell % kColumns;
    const uint32_t x0 = col * f.width / kColumns + f.width / (kColumns * 4);
    const uint32_t x1 = (col + 1) * f.width / kColumns - f.width / (kColumns * 4);
    for (uint32_t y = top + row * band + band / 4; y < top + (row + 1) * band - band / 4; ++y)
      for (uint32_t x = x0; x < x1; ++x) sample(f.y[size_t(y) * f.y_stride + x]);
  };
  for (unsigned cell = 0; cell < means.size(); ++cell) {
    uint64_t sum = 0, count = 0;
    pixels(cell, [&](uint8_t value) { sum += value; ++count; });
    if (!count) return -1;
    means[cell] = double(sum) / count;
  }
  // The sync row supplies black/white reference levels, accommodating range
  // conversion and moderate brightness changes without guessing from data bits.
  double black = 0, white = 0; unsigned blacks = 0, whites = 0;
  for (unsigned col = 0; col < kColumns; ++col) {
    if ((kSync >> (7 - col)) & 1) { white += means[col]; ++whites; }
    else { black += means[col]; ++blacks; }
  }
  black /= blacks; white /= whites;
  const double contrast = white - black;
  if (contrast < 100) return -1;
  std::array<uint8_t, kRows> bytes{};
  for (unsigned cell = 0; cell < means.size(); ++cell) {
    const bool bit = means[cell] > (white + black) / 2;
    const double level = bit ? white : black;
    if (std::abs(means[cell] - level) > contrast / 4) return -1;
    unsigned bad = 0, count = 0;
    pixels(cell, [&](uint8_t value) { bad += std::abs(value - level) > contrast / 3; ++count; });
    if (bad * 10 > count) return -1;
    bytes[cell / kColumns] = uint8_t((bytes[cell / kColumns] << 1) | bit);
  }
  const uint16_t value = uint16_t((unsigned(bytes[1]) << 8) | bytes[2]);
  return bytes[0] == kSync && bytes[3] == counter_crc(value) ? int(value) : -1;
}
}  // namespace zc
