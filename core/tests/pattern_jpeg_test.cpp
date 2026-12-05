// Offline camera path: production negotiated I420 resize -> RGB -> JPEG 4:2:0
// encode/decode -> limited-range luma, with padded receiver strides.
#include "zc/video_source.h"
#include "camera_frame.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <jpeglib.h>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
std::vector<uint8_t> frame_rgb(const zc::Frame& f) {
  std::vector<uint8_t> rgb(size_t(f.width) * f.height * 3);
  for (unsigned y = 0; y < f.height; ++y) for (unsigned x = 0; x < f.width; ++x) {
    const int l = std::max(0, int(f.y[size_t(y) * f.y_stride + x]) - 16);
    const int u = int(f.u[size_t(y / 2) * f.uv_stride + x / 2]) - 128;
    const int v = int(f.v[size_t(y / 2) * f.uv_stride + x / 2]) - 128;
    const auto at = (size_t(y) * f.width + x) * 3;
    rgb[at] = uint8_t(std::clamp((298 * l + 409 * v + 128) >> 8, 0, 255));
    rgb[at + 1] = uint8_t(std::clamp((298 * l - 100 * u - 208 * v + 128) >> 8, 0, 255));
    rgb[at + 2] = uint8_t(std::clamp((298 * l + 516 * u + 128) >> 8, 0, 255));
  }
  return rgb;
}
std::vector<uint8_t> jpeg_roundtrip(std::vector<uint8_t>& rgb, unsigned w, unsigned h, int quality) {
  jpeg_compress_struct enc{}; jpeg_error_mgr enc_error{};
  enc.err = jpeg_std_error(&enc_error); jpeg_create_compress(&enc);
  unsigned char* compressed = nullptr; unsigned long length = 0;
  jpeg_mem_dest(&enc, &compressed, &length);
  enc.image_width = w; enc.image_height = h; enc.input_components = 3; enc.in_color_space = JCS_RGB;
  jpeg_set_defaults(&enc); jpeg_set_quality(&enc, quality, TRUE);
  enc.comp_info[0].h_samp_factor = enc.comp_info[0].v_samp_factor = 2;
  for (int c = 1; c < 3; ++c) enc.comp_info[c].h_samp_factor = enc.comp_info[c].v_samp_factor = 1;
  jpeg_start_compress(&enc, TRUE);
  while (enc.next_scanline < h) {
    JSAMPROW row = rgb.data() + size_t(enc.next_scanline) * w * 3;
    jpeg_write_scanlines(&enc, &row, 1);
  }
  jpeg_finish_compress(&enc); jpeg_destroy_compress(&enc);
  jpeg_decompress_struct dec{}; jpeg_error_mgr dec_error{};
  dec.err = jpeg_std_error(&dec_error); jpeg_create_decompress(&dec);
  jpeg_mem_src(&dec, compressed, length); jpeg_read_header(&dec, TRUE);
  dec.out_color_space = JCS_RGB; jpeg_start_decompress(&dec);
  require(dec.output_width == w && dec.output_height == h && dec.output_components == 3, "JPEG dimensions");
  std::vector<uint8_t> result(size_t(w) * h * 3);
  while (dec.output_scanline < h) {
    JSAMPROW row = result.data() + size_t(dec.output_scanline) * w * 3;
    jpeg_read_scanlines(&dec, &row, 1);
  }
  jpeg_finish_decompress(&dec); jpeg_destroy_decompress(&dec); std::free(compressed);
  return result;
}
}
int main() {
  try {
    auto source = zc::make_test_pattern(640, 360, 15);
    std::vector<uint8_t> i420(640 * 360 * 3 / 2);
    // Extremes, carries, wraparound, every bit alone/inverted, deterministic
    // mixed values: avoid a test that only succeeds on long uniform runs.
    std::vector<uint64_t> counters{0, 1, 127, 128, 255, 256, 32767, 32768, 65535, 65536, 65537};
    for (unsigned bit = 0; bit < 16; ++bit) {
      counters.push_back(1u << bit); counters.push_back(65535u ^ (1u << bit));
    }
    for (unsigned i = 0; i < 64; ++i) counters.push_back((i * 7919u) % 65536);
    zc::detail::CameraFrame negotiated;
    require(negotiated.set_size(320,180), "Negotiated 320x180");
    unsigned checked = 0;
    for (auto counter : counters) for (int quality : {10, 25, 50}) {
      auto rgb = frame_rgb(negotiated.render(*source,counter));
      auto degraded = jpeg_roundtrip(rgb, 320, 180, quality);
      require(degraded != rgb, "Must test a genuinely lossy JPEG round trip");
      constexpr unsigned stride = 337;
      std::vector<uint8_t> luma(stride * 180, 0xff);
      for (unsigned y = 0; y < 180; ++y) for (unsigned x = 0; x < 320; ++x) {
        const auto at = (size_t(y) * 320 + x) * 3;
        luma[size_t(y) * stride + x] = uint8_t(16 + ((66 * degraded[at] + 129 * degraded[at + 1] + 25 * degraded[at + 2] + 128) >> 8));
      }
      zc::Frame frame{320, 180, luma.data(), nullptr, nullptr, stride, 0};
      require(zc::decode_test_pattern(frame) == int(counter % 65536), "320x180 JPEG-degraded counter mismatch");
      // Flip one full data cell, preserving sync: the CRC must reject it.
      for (unsigned y = 120; y < 140; ++y) for (unsigned x = 0; x < 40; ++x)
        luma[size_t(y) * stride + x] = uint8_t(251 - luma[size_t(y) * stride + x]);
      require(zc::decode_test_pattern(frame) == -1, "Corrupted data cell must fail CRC");
      ++checked;
    }
    // Corrupt sync separately; checksum alone is not enough to identify video.
    source->render(12345, i420.data());
    for (unsigned y = 200; y < 240; ++y) std::fill_n(i420.data() + y * 640, 80, 16);
    require(zc::decode_test_pattern({640,360,i420.data(),nullptr,nullptr,640,0}) == -1, "Corrupted sync must not decode");
    std::cout << checked << " 640x360 -> 320x180 JPEG 4:2:0 round trips (quality 10/25/50), padded stride, CRC/sync rejection passed\n";
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
