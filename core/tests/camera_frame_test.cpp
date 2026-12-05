#include "camera_frame.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
void require(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
std::vector<uint8_t> rgb_crop(const std::vector<uint8_t>& src) {
  std::vector<uint8_t> out(320 * 180 * 3);
  for (unsigned y = 0; y < 180; ++y) for (unsigned x = 0; x < 320; ++x) {
    const unsigned sx = x + 160, sy = y + 90;
    const int l = std::max(0, int(src[sy * 640 + sx]) - 16);
    const int u = int(src[640 * 360 + (sy / 2) * 320 + sx / 2]) - 128;
    const int v = int(src[640 * 360 * 5 / 4 + (sy / 2) * 320 + sx / 2]) - 128;
    const auto at = (y * 320 + x) * 3;
    out[at] = uint8_t(std::clamp((298 * l + 409 * v + 128) >> 8, 0, 255));
    out[at + 1] = uint8_t(std::clamp((298 * l - 100 * u - 208 * v + 128) >> 8, 0, 255));
    out[at + 2] = uint8_t(std::clamp((298 * l + 516 * u + 128) >> 8, 0, 255));
  }
  return out;
}
void captured_crop() {
  std::ifstream file(ZC_CROPPED_FRAME, std::ios::binary);
  std::string magic; unsigned w = 0, h = 0, max = 0;
  file >> magic >> w >> h >> max;
  require(magic == "P6" && w == 320 && h == 180 && max == 255 && file.get() == '\n', "Fixture PPM header");
  const std::vector<uint8_t> rgb{std::istreambuf_iterator<char>(file), {}};
  require(rgb.size() == size_t(w) * h * 3, "Fixture PPM payload");
  std::vector<uint8_t> y(size_t(w) * h);
  for (size_t i = 0; i < y.size(); ++i)
    y[i] = uint8_t(16 + ((66 * rgb[i * 3] + 129 * rgb[i * 3 + 1] + 25 * rgb[i * 3 + 2] + 128) >> 8));
  require(zc::decode_test_pattern({w,h,y.data(),nullptr,nullptr,w,0}) == -1, "Must not invent a counter from cropped-away bits");
  auto pattern = zc::make_test_pattern(640,360,15);
  std::vector<uint8_t> src(640 * 360 * 3 / 2);
  double best = std::numeric_limits<double>::max(); unsigned best_index = 0;
  for (unsigned index = 0; index < 240; ++index) {
    pattern->render(index, src.data());
    const auto expected = rgb_crop(src);
    uint64_t error = 0;
    for (size_t i = 0; i < rgb.size(); ++i) error += unsigned(std::abs(int(rgb[i]) - expected[i]));
    const double mae = double(error) / rgb.size();
    if (mae < best) { best = mae; best_index = index; }
  }
  std::cout << "Captured crop: closest source index modulo 240=" << best_index << "; RGB mean absolute error=" << best << '\n';
  require(best < 8, "Live PPM must match centered unscaled crop");
  // Information-theoretic regression: different valid counters give IDENTICAL
  // crops. Decoder changes alone cannot recover the absent low byte and CRC.
  pattern->render(best_index,src.data()); const auto first = rgb_crop(src);
  pattern->render(best_index + 240,src.data());
  require(first == rgb_crop(src), "Two distinct counters should have identical captured regions");
}
struct Source final : zc::VideoSource {
  std::shared_ptr<zc::VideoSource> inner = zc::make_test_pattern(640,360,15);
  unsigned pulls = 0;
  uint32_t width() const override { return inner->width(); }
  uint32_t height() const override { return inner->height(); }
  unsigned fps() const override { return inner->fps(); }
  void render(uint64_t index, uint8_t* out) override { ++pulls; inner->render(index,out); }
};
void renegotiation() {
  Source source; zc::detail::CameraFrame output;
  require(!output.ready(), "No sending before negotiated dimensions");
  for (auto [w,h] : {std::pair{1280u,720u}, {320u,180u}, {160u,90u}, {640u,480u}, {640u,360u}}) {
    require(output.set_size(w,h), "Valid capability");
    for (uint64_t index : {0ull,1ull,241ull,65535ull,65536ull}) {
      const auto pulls = source.pulls;
      const auto frame = output.render(source,index);
      require(source.pulls == pulls + 1, "Exactly one render per sent frame");
      require(frame.width == w && frame.height == h && frame.y_stride == w && frame.uv_stride == w/2, "Use current negotiated dimensions/stride");
      require(frame.u == frame.y + size_t(w)*h && frame.v == frame.y + size_t(w)*h*5/4, "Contiguous I420 send buffer");
      require(zc::decode_test_pattern(frame) == int(index % 65536), "Negotiated frame must retain complete counter");
    }
  }
  for (auto [w,h] : {std::pair{0u,180u}, {321u,180u}, {320u,181u}, {10000u,10000u}})
    require(!output.set_size(w,h) && !output.ready(), "Invalid capability disables sending");
  output.set_size(320,180); output.clear(); require(!output.ready(), "Uninitialize clears dimensions");
}
}
int main() {
  try { captured_crop(); renegotiation(); std::cout << "Captured PPM rejection, crop reproduction and negotiated camera resizing passed\n"; }
  catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
