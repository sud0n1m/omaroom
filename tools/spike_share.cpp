// zc-spike-share: portal + PipeWire capture only. No SDK, no meeting.
// Shows the portal picker, writes the first frame (after I420 conversion) as
// PPM, prints negotiated format/size/fps for a few seconds and exits.
#include "portal_capture.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
std::atomic<bool> interrupted{false};

std::string stamp() {
  static const auto start = Clock::now();
  char buf[32];
  std::snprintf(buf, sizeof buf, "[%7.3f] ", std::chrono::duration<double>(Clock::now() - start).count());
  return buf;
}

std::string rate(uint32_t num, uint32_t den) {
  if (!num) return "variable";
  char buf[32]; std::snprintf(buf, sizeof buf, "%.2f", double(num) / (den ? den : 1)); return buf;
}

struct Spike final : zc::CaptureSink {
  std::string ppm_path;
  std::mutex m; std::condition_variable cv;
  bool stopped = false, error = false, first_written = false;
  std::string reason;
  Clock::time_point first_frame{};
  uint64_t frames = 0, window_frames = 0;
  uint32_t width = 0, height = 0;
  Clock::time_point window_start{};

  void on_capture_status(const std::string& detail) override {
    std::cout << stamp() << "status: " << detail << std::endl;
    if (detail.starts_with("portal picker shown")) std::cout << stamp() << "PICKER UP: choose a screen or window in the portal dialog" << std::endl;
  }
  void on_capture_format(const zc::CaptureInfo& i) override {
    std::cout << stamp() << "format: " << i.format << " " << i.width << "x" << i.height
              << " framerate=" << rate(i.framerate_num, i.framerate_den)
              << " max_framerate=" << rate(i.max_framerate_num, i.max_framerate_den)
              << " node=" << i.node_id << " source_type=" << i.source_type << " cursor=" << i.cursor_mode
              << " frames=" << i.frame_width << "x" << i.frame_height << std::endl;
  }
  void on_capture_frame(const zc::Frame& f) override {
    std::lock_guard lock(m);
    const auto now = Clock::now();
    if (!frames) { first_frame = window_start = now; cv.notify_all(); }
    ++frames; ++window_frames; width = f.width; height = f.height;
    if (!first_written) {
      first_written = true;
      std::vector<uint8_t> rgb(size_t(f.width) * f.height * 3);
      zc::capture_detail::i420_to_rgb(f, rgb.data());
      std::filesystem::create_directories(std::filesystem::path(ppm_path).parent_path());
      std::ofstream out(ppm_path, std::ios::binary);
      out << "P6\n" << f.width << " " << f.height << "\n255\n";
      out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
      std::cout << stamp() << "first frame " << f.width << "x" << f.height << " written to " << ppm_path
                << (out ? "" : " (WRITE FAILED)") << std::endl;
    }
    const double elapsed = std::chrono::duration<double>(now - window_start).count();
    if (elapsed >= 1.0) {
      std::cout << stamp() << "frames: " << f.width << "x" << f.height << " delivered_fps="
                << rate(uint32_t(window_frames * 100 / elapsed), 100) << " total=" << frames << std::endl;
      window_frames = 0; window_start = now;
    }
  }
  void on_capture_stopped(const std::string& r, bool e) override {
    std::lock_guard lock(m); stopped = true; error = e; reason = r; cv.notify_all();
  }
};
}  // namespace

int main(int argc, char** argv) {
  double seconds = 5, picker_timeout = 180;
  unsigned fps = 15;
  std::string out = "build/spike/share-first.ppm";
  bool monitors_only = false;
  zc::PortalCaptureOptions options;
  try { options = zc::capture_detail::share_capture_options(); }
  catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 2; }
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string { if (i + 1 >= argc) { std::cerr << a << " needs a value\n"; std::exit(2); } return argv[++i]; };
    if (a == "--seconds") seconds = std::stod(next());
    else if (a == "--picker-timeout") picker_timeout = std::stod(next());
    else if (a == "--fps") fps = unsigned(std::stoul(next()));
    else if (a == "--out") out = next();
    else if (a == "--monitors-only") monitors_only = true;
    else if (a == "--no-downscale") { options.max_width = 0; options.max_height = 0; }
    else if (a == "--max-width") {
      try { options.max_width = zc::capture_detail::parse_share_max_width(next()); }
      catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 2; }
    }
    else {
      std::cerr << "usage: zc-spike-share [--seconds 5] [--fps 15] [--out build/spike/share-first.ppm]\n"
                   "                      [--picker-timeout 180] [--monitors-only] [--max-width 1920] [--no-downscale]\n";
      return a == "--help" || a == "-h" ? 0 : 2;
    }
  }
  std::signal(SIGINT, [](int) { interrupted = true; });
  std::signal(SIGTERM, [](int) { interrupted = true; });

  Spike spike; spike.ppm_path = out;
  options.max_fps = fps; options.allow_windows = !monitors_only;
  zc::PortalCapture capture(spike, options);
  std::cout << stamp() << "requesting ScreenCast session (fps cap " << fps << ")" << std::endl;
  capture.start();
  const auto begin = Clock::now();
  {
    std::unique_lock lock(spike.m);
    for (;;) {
      spike.cv.wait_for(lock, std::chrono::milliseconds(100));
      if (spike.stopped || interrupted) break;
      const auto now = Clock::now();
      if (!spike.frames && now - begin > std::chrono::duration<double>(picker_timeout)) {
        std::cout << stamp() << "no frame within " << picker_timeout << " s" << std::endl; break;
      }
      if (spike.frames && now - spike.first_frame >= std::chrono::duration<double>(seconds)) break;
    }
  }
  capture.stop();
  std::unique_lock lock(spike.m);
  spike.cv.wait_for(lock, std::chrono::seconds(10), [&] { return spike.stopped; });
  const double streamed = spike.frames ? std::chrono::duration<double>(Clock::now() - spike.first_frame).count() : 0;
  std::cout << stamp() << "stopped: " << (spike.stopped ? spike.reason : "(no stop callback)")
            << (spike.error ? " [error]" : "") << "\n"
            << stamp() << "summary: frames=" << spike.frames << " size=" << spike.width << "x" << spike.height
            << " avg_fps=" << (streamed > 0 ? rate(uint32_t(spike.frames * 100 / streamed), 100) : "n/a")
            << (interrupted ? " interrupted" : "") << std::endl;
  lock.unlock();
  return spike.error ? 1 : spike.frames ? 0 : 3;
}
