// Outgoing media offline: test-pattern codec and the fake virtual camera.
#include "zc/client.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
zc::Frame view(const std::vector<uint8_t>& b, uint32_t w, uint32_t h) {
  return {w, h, b.data(), b.data() + size_t(w) * h, b.data() + size_t(w) * h * 5 / 4, w, w / 2};
}
struct Observer final : zc::ClientEvents, zc::FrameSink {
  zc::Client* client = nullptr;
  std::mutex mutex; std::condition_variable changed;
  zc::MeetingState state = zc::MeetingState::Idle;
  bool self_video = false, errors = false, bad = false;
  std::vector<int> counters, share_counters; std::vector<std::string> diagnostics;
  bool self_sharing = false;
  void on_state(zc::MeetingState s, const std::string&) override { std::lock_guard l(mutex); state = s; changed.notify_all(); }
  void on_participants(const std::vector<zc::Participant>& all) override {
    std::lock_guard l(mutex);
    for (const auto& p : all) if (p.is_self) {
      if (p.video_on && !self_video) client->subscribe_video(p.id, 640, 360);
      self_video = p.video_on;
      if (p.sharing && !self_sharing) client->subscribe_share(p.id);
      self_sharing = p.sharing;
    }
    changed.notify_all();
  }
  void on_active_speaker(zc::UserId) override {}
  void on_chat(const zc::ChatMessage&) override {}
  void on_ai_companion(bool, const std::string&) override {}
  void on_error(const std::string& e) override { std::cerr << "error (may be expected): " << e << '\n'; std::lock_guard l(mutex); errors = true; changed.notify_all(); }
  void on_diagnostic(const std::string& d) override { std::lock_guard l(mutex); diagnostics.push_back(d); changed.notify_all(); }
  void on_frame(zc::UserId id, zc::StreamKind kind, const zc::Frame& f) override {
    std::lock_guard l(mutex);
    if (kind == zc::StreamKind::Share && id == 1) {
      bad |= f.width != 1280 || f.height != 720;
      share_counters.push_back(zc::decode_test_pattern(f)); changed.notify_all(); return;
    }
    if (kind != zc::StreamKind::Video || id != 1) return;
    bad |= f.width != 640 || f.height != 360;
    counters.push_back(zc::decode_test_pattern(f)); changed.notify_all();
  }
  void on_stream_end(zc::UserId, zc::StreamKind) override {}
  template <class P> bool wait(P predicate, int ms = 3000) {
    std::unique_lock l(mutex); return changed.wait_for(l, std::chrono::milliseconds(ms), predicate);
  }
  bool saw(const std::string& prefix) {
    for (const auto& d : diagnostics) if (d.starts_with(prefix)) return true;
    return false;
  }
};
void pattern_codec() {
  for (auto [w, h] : {std::pair{640u, 360u}, std::pair{1280u, 720u}}) {
    auto source = zc::make_test_pattern(w, h, 15);
    require(source->width() == w && source->height() == h && source->fps() == 15, "Pattern geometry");
    std::vector<uint8_t> buffer(size_t(w) * h * 3 / 2);
    for (uint64_t i : {0ull, 1ull, 2ull, 255ull, 4660ull, 65535ull, 65536ull + 7}) {
      source->render(i, buffer.data());
      require(zc::decode_test_pattern(view(buffer, w, h)) == int(i % 65536), "Pattern counter round trip");
      // Simulate a receiver-side 2x downscale plus coding noise.
      const uint32_t hw = w / 2, hh = h / 2;
      std::vector<uint8_t> half(size_t(hw) * hh * 3 / 2, 128);
      for (uint32_t y = 0; y < hh; ++y) for (uint32_t x = 0; x < hw; ++x)
        half[size_t(y) * hw + x] = uint8_t(std::clamp(int(buffer[size_t(y * 2) * w + x * 2]) + int((x * 7 + y * 13) % 41) - 20, 0, 255));
      require(zc::decode_test_pattern(view(half, hw, hh)) == int(i % 65536), "Pattern counter after downscale/noise");
    }
  }
  std::vector<uint8_t> ramp(640 * 360 * 3 / 2, 128);  // the fake's remote-camera ramp
  for (uint64_t tick = 0; tick < 400; ++tick) {
    for (uint32_t y = 0; y < 360; ++y) for (uint32_t x = 0; x < 640; ++x) ramp[y * 640 + x] = uint8_t(16 + (x + y + tick * 4 + 2 * 23) % 220);
    require(zc::decode_test_pattern(view(ramp, 640, 360)) == -1, "Ramp frames must not decode");
  }
  std::vector<uint8_t> grey(640 * 360 * 3 / 2, 128);
  require(zc::decode_test_pattern(view(grey, 640, 360)) == -1, "Grey frame is not a pattern");
  bool rejected = false;
  try { zc::make_test_pattern(641, 360, 15); } catch (const std::invalid_argument&) { rejected = true; }
  require(rejected, "Odd width must be rejected");
}
void fake_share_source() {
  Observer o; auto c = zc::make_fake_client(); o.client = c.get();
  c->set_events(&o); c->set_frame_sink(&o);
  c->join({"123", "", "Share", ""});
  require(o.wait([&] { return o.state == zc::MeetingState::InMeeting; }), "Join");
  c->start_share_source(zc::make_test_pattern(1280, 720, 15));
  require(o.wait([&] { return o.share_counters.size() >= 10; }), "Share source loopback frames");
  {
    std::lock_guard l(o.mutex);
    require(o.self_sharing && !o.bad && o.saw("share onStartSend"), "Self sharing");
    for (size_t i = 1; i < o.share_counters.size(); ++i) require(o.share_counters[i] == o.share_counters[i - 1] + 1, "Share counters increase");
  }
  c->start_share_source(zc::make_test_pattern(1280, 720, 15));  // second start is rejected
  require(o.wait([&] { return o.errors; }), "Double share rejected");
  { std::lock_guard l(o.mutex); o.errors = false; }
  c->stop_share();
  require(o.wait([&] { return !o.self_sharing && o.saw("share onStopSend"); }), "Share stop");
  c->leave();
  require(o.wait([&] { return o.state == zc::MeetingState::Ended; }), "Leave");
  c->set_events(nullptr); c->set_frame_sink(nullptr);
  require(!o.errors, "No errors after stop");
}
void fake_virtual_camera() {
  Observer o; auto c = zc::make_fake_client(); o.client = c.get();
  c->set_events(&o); c->set_frame_sink(&o);
  c->set_virtual_camera(zc::make_test_pattern(640, 360, 15));
  c->join({"123", "", "Camera", ""});
  require(o.wait([&] { return o.counters.size() >= 20; }), "Virtual camera loopback frames");
  {
    std::lock_guard l(o.mutex);
    require(o.self_video && !o.bad && o.saw("virtual camera onStartSend"), "Virtual camera turns self video on");
    for (size_t i = 1; i < o.counters.size(); ++i) require(o.counters[i] == o.counters[i - 1] + 1, "Counters increase by one per frame");
    require(o.counters.front() >= 0, "Counter decodes");
  }
  c->set_virtual_camera(nullptr);
  require(o.wait([&] { return !o.self_video; }), "Clearing the camera turns video off");
  require(o.wait([&] { return o.saw("virtual camera onStopSend"); }), "Stop diagnostic");
  c->leave();
  require(o.wait([&] { return o.state == zc::MeetingState::Ended; }), "Leave");
  c->set_events(nullptr); c->set_frame_sink(nullptr);
  require(!o.errors, "No errors");
}
}  // namespace
void sdk_data_dir_names() {
  zc::validate_sdk_data_dir("omaroom-b_2");
  for (const char* bad : {"", "Upper", "../escape", "a/b", "with space", "012345678901234567890123456789012"}) {
    bool rejected = false;
    try { zc::validate_sdk_data_dir(bad); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "Invalid SDK data dir accepted");
  }
}
int main() {
  try {
    sdk_data_dir_names();
    pattern_codec();
    fake_virtual_camera();
    fake_share_source();
    std::cout << "Outgoing: pattern codec (scaled/noisy), fake virtual camera and share source loopback, SDK data dir names passed\n";
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
