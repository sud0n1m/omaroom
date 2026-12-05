// Offline checks for portal capture: conversion, portal helpers, lifecycle
// without a portal, and the fake client's self-share path. No picker opens.
#include "portal_capture.h"
#include "zc/client.h"

#include <glib.h>

#include <chrono>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <vector>

using namespace zc;
using namespace zc::capture_detail;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static bool near(int a, int b) { return std::abs(a - b) <= 1; }

static void share_sizes() {
  struct Case { uint32_t w, h, ow, oh; };
  for (const auto c : {Case{6144,3456,1920,1080}, Case{2880,1800,1728,1080},
                       Case{1280,720,1280,720}, Case{1080,1920,606,1080},
                       Case{1921,1081,1920,1080}, Case{0,720,0,0}}) {
    const auto size=select_share_size(c.w,c.h);
    CHECK(size.width==c.ow); CHECK(size.height==c.oh);
  }
  auto small=select_share_size(6144,3456,1280,1080);
  CHECK(small.width==1280 && small.height==720);
  auto unbounded=select_share_size(6144,3456,0,0);
  CHECK(unbounded.width==6144 && unbounded.height==3456);
  CHECK(parse_share_max_width("1280")==1280);
  for (const auto* bad : {"", "0", "-1", "1920px", "8193", "999999999999999", " 1920"}) {
    bool rejected=false; try { (void)parse_share_max_width(bad); } catch (const std::invalid_argument&) { rejected=true; }
    CHECK(rejected);
  }
  const char* previous=std::getenv("ZC_SHARE_MAX_WIDTH"); const std::string saved=previous?previous:""; const bool had=previous;
  setenv("ZC_SHARE_MAX_WIDTH","1280",1); CHECK(share_capture_options().max_width==1280);
  if (had) setenv("ZC_SHARE_MAX_WIDTH",saved.c_str(),1); else unsetenv("ZC_SHARE_MAX_WIDTH");

  // Two-stage RGB path: full image survives 2x box + fractional 12x8->8x6,
  // with distinct chroma planes and sentinels beyond the exact frame length.
  constexpr unsigned w=24,h=16,ow=8,oh=6;
  std::vector<uint8_t> rgb(w*h*4),half(w*h*3/8),out(ow*oh*3/2+16,0xEE);
  for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
    const size_t i=(y*w+x)*4; rgb[i]=uint8_t(x*8); rgb[i+1]=uint8_t(y*12); rgb[i+2]=240;
  }
  rgbx_to_i420_half(rgb.data(),w*4,w,h,false,half.data());
  resize_i420(half.data(),{w/2,h/2},out.data(),{ow,oh});
  CHECK(out[0]<out[ow-1]); CHECK(out[0]<out[(oh-1)*ow]);
  // Independent analytic bilinear samples at opposing corners, per plane.
  for (unsigned plane=0;plane<3;++plane) {
    unsigned sw=plane?w/4:w/2,sh=plane?h/4:h/2,dw=plane?ow/2:ow,dh=plane?oh/2:oh;
    size_t si=plane==0?0:plane==1?w*h/4:w*h*5/16;
    size_t di=plane==0?0:plane==1?ow*oh:ow*oh*5/4;
    for (unsigned y : {0u,dh-1}) for (unsigned x : {0u,dw-1}) {
      double sx=(x+0.5)*sw/dw-0.5,sy=(y+0.5)*sh/dh-0.5;
      unsigned x0=unsigned(sx),y0=unsigned(sy); double fx=sx-x0,fy=sy-y0;
      double expected=half[si+y0*sw+x0]*(1-fx)*(1-fy)+half[si+y0*sw+x0+1]*fx*(1-fy)+
        half[si+(y0+1)*sw+x0]*(1-fx)*fy+half[si+(y0+1)*sw+x0+1]*fx*fy;
      CHECK(near(out[di+y*dw+x],int(expected+0.5)));
    }
  }
  for (size_t i=ow*oh*3/2;i<out.size();++i) CHECK(out[i]==0xEE);
  std::vector<uint8_t> copy(half.size()); resize_i420(half.data(),{w/2,h/2},copy.data(),{w/2,h/2}); CHECK(copy==half);
  // I420 half-plane path agrees with fractional resizer for exact 2x.
  std::vector<uint8_t> plane(16*12),halved(8*6),resized(8*6*3/2);
  for (unsigned i=0;i<plane.size();++i) plane[i]=uint8_t(i);
  halve_plane(plane.data(),16,16,12,halved.data());
  plane.resize(16*12*3/2,128); resize_i420(plane.data(),{16,12},resized.data(),{8,6});
  CHECK(std::equal(halved.begin(),halved.end(),resized.begin()));
}

// Byte-for-byte differential check against the original scalar bilinear math.
// Includes upsampling, edges, single-pixel chroma, and fractional reductions.
static void resize_equivalence() {
  for (const auto input : {ShareSize{2,2}, ShareSize{18,14}, ShareSize{64,36}})
    for (const auto output : {ShareSize{2,2}, ShareSize{10,8}, ShareSize{34,22}, ShareSize{80,48}}) {
      std::vector<uint8_t> source(size_t(input.width)*input.height*3/2);
      uint32_t seed=57;
      for (auto& byte:source) { seed=seed*1664525u+1013904223u; byte=uint8_t(seed>>24); }
      std::vector<uint8_t> actual(size_t(output.width)*output.height*3/2+8,0xEE);
      resize_i420(source.data(),input,actual.data(),output);
      size_t si=0,di=0;
      for (int plane=0;plane<3;++plane) {
        const auto sw=input.width/(plane?2:1),sh=input.height/(plane?2:1);
        const auto dw=output.width/(plane?2:1),dh=output.height/(plane?2:1);
        for (uint32_t y=0;y<dh;++y) for (uint32_t x=0;x<dw;++x) {
          const double sy=std::clamp((y+0.5)*sh/dh-0.5,0.0,double(sh-1));
          const double sx=std::clamp((x+0.5)*sw/dw-0.5,0.0,double(sw-1));
          const auto x0=uint32_t(sx),x1=std::min(x0+1,sw-1),y0=uint32_t(sy),y1=std::min(y0+1,sh-1);
          const double fx=sx-x0,fy=sy-y0;
          const double top=source[si+y0*sw+x0]*(1-fx)+source[si+y0*sw+x1]*fx;
          const double bottom=source[si+y1*sw+x0]*(1-fx)+source[si+y1*sw+x1]*fx;
          CHECK(actual[di+y*dw+x]==uint8_t(std::lround(top*(1-fy)+bottom*fy)));
        }
        si+=size_t(sw)*sh; di+=size_t(dw)*dh;
      }
      for (size_t i=di;i<actual.size();++i) CHECK(actual[i]==0xEE);
    }
}

static void conversion() {
  struct Case { uint8_t r, g, b, y, u, v; } cases[] = {
    {0, 0, 0, 16, 128, 128}, {255, 255, 255, 235, 128, 128},
    {255, 0, 0, 82, 90, 240}, {0, 255, 0, 145, 54, 34}, {0, 0, 255, 41, 240, 110},
  };
  for (const auto& c : cases)
    for (bool bgr : {true, false}) {
      const uint32_t w = 4, h = 2; const size_t stride = w * 4 + 12;  // padded rows
      std::vector<uint8_t> src(stride * h, 0xEE);
      for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
          uint8_t* p = &src[y * stride + x * 4];
          p[0] = bgr ? c.b : c.r; p[1] = c.g; p[2] = bgr ? c.r : c.b; p[3] = 0x42;
        }
      std::vector<uint8_t> dst(w * h * 3 / 2);
      rgbx_to_i420(src.data(), stride, w, h, bgr, dst.data());
      for (uint32_t i = 0; i < w * h; ++i) CHECK(near(dst[i], c.y));
      for (uint32_t i = 0; i < w * h / 4; ++i) { CHECK(near(dst[w * h + i], c.u)); CHECK(near(dst[w * h * 5 / 4 + i], c.v)); }
      Frame f{w, h, dst.data(), dst.data() + w * h, dst.data() + w * h * 5 / 4, w, w / 2, 0, 0};
      std::vector<uint8_t> rgb(w * h * 3);
      i420_to_rgb(f, rgb.data());
      CHECK(std::abs(rgb[0] - c.r) <= 3 && std::abs(rgb[1] - c.g) <= 3 && std::abs(rgb[2] - c.b) <= 3);
    }
  // Chroma is the 2x2 average: black and white columns give neutral chroma.
  const uint8_t px[] = {0, 0, 0, 0, 255, 255, 255, 0, 0, 0, 0, 0, 255, 255, 255, 0};
  uint8_t out[6];
  rgbx_to_i420(px, 8, 2, 2, true, out);
  CHECK(out[0] == 16 && out[1] == 235 && near(out[4], 128) && near(out[5], 128));
}

// The fused 2x path must equal "box-average 2x2, then convert" and keep
// solid colours exact.
static void downscale() {
  const uint32_t w = 8, h = 8; const size_t stride = w * 4 + 16;
  std::vector<uint8_t> src(stride * h, 0);
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      uint8_t* p = &src[y * stride + x * 4];
      p[0] = uint8_t(x * 31); p[1] = uint8_t(y * 29); p[2] = uint8_t((x + y) * 13); p[3] = 0;
    }
  std::vector<uint8_t> half(w / 2 * h / 2 * 3 / 2), boxed(w / 2 * 4 * (h / 2)), expect(half.size());
  rgbx_to_i420_half(src.data(), stride, w, h, true, half.data());
  for (uint32_t y = 0; y < h / 2; ++y)
    for (uint32_t x = 0; x < w / 2; ++x)
      for (int c = 0; c < 4; ++c) {
        const uint8_t* a = &src[(y * 2) * stride + x * 8 + c]; const uint8_t* b = a + stride;
        boxed[(y * (w / 2) + x) * 4 + c] = uint8_t((a[0] + a[4] + b[0] + b[4] + 2) >> 2);
      }
  rgbx_to_i420(boxed.data(), w / 2 * 4, w / 2, h / 2, true, expect.data());
  for (size_t i = 0; i < half.size(); ++i) CHECK(near(half[i], expect[i]));
  std::vector<uint8_t> plane = {10, 20, 30, 40, 50, 60, 70, 80}, out(2);
  halve_plane(plane.data(), 4, 4, 2, out.data());
  CHECK(out[0] == 35 && out[1] == 55);
}

static void helpers() {
  CHECK(request_path(":1.42", "omaroom7_1") == "/org/freedesktop/portal/desktop/request/1_42/omaroom7_1");
  GVariant* results = g_variant_ref_sink(g_variant_parse(nullptr,
      "{'streams': <[(uint32 57, {'source_type': <uint32 1>, 'size': <(2880, 1800)>, 'position': <(0, 0)>})]>}",
      nullptr, nullptr, nullptr));
  const auto s = parse_start_results(results);
  CHECK(s.ok && s.node_id == 57 && s.source_type == 1 && s.width == 2880 && s.height == 1800);
  g_variant_unref(results);
  GVariant* empty = g_variant_ref_sink(g_variant_parse(nullptr, "@a{sv} {}", nullptr, nullptr, nullptr));
  CHECK(!parse_start_results(empty).ok);
  g_variant_unref(empty);
  CHECK(!parse_start_results(nullptr).ok);

  FrameThrottle throttle(15);
  int accepted = 0;
  for (int i = 0; i < 60; ++i) accepted += throttle.accept(int64_t(i) * 1000000 / 60);  // 1 s at 60 fps
  CHECK(accepted == 15);
  FrameThrottle slow(15);
  accepted = 0;
  for (int i = 0; i < 10; ++i) accepted += slow.accept(int64_t(i) * 100000);  // 10 fps passes untouched
  CHECK(accepted == 10);
}

struct Recorder final : CaptureSink {
  std::mutex m; std::condition_variable cv;
  int stops = 0; bool error = false; std::string reason;
  void on_capture_frame(const Frame&) override {}
  void on_capture_stopped(const std::string& r, bool e) override {
    std::lock_guard lock(m); ++stops; error = e; reason = r; cv.notify_all();
  }
};

static void lifecycle() {
  { Recorder r; PortalCapture c(r); c.stop(); }  // never started: no callbacks
  setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/omaroom-test-bus", 1);
  {
    Recorder r;
    {
      PortalCapture c(r);
      c.start(); c.start();
      std::unique_lock lock(r.m);
      CHECK(r.cv.wait_for(lock, std::chrono::seconds(10), [&] { return r.stops > 0; }));
      CHECK(r.error);
      std::cout << "no-bus stop: " << r.reason << "\n";
    }
    CHECK(r.stops == 1);
  }
  {
    Recorder r;
    { PortalCapture c(r); c.start(); c.stop(); c.stop(); }  // destructor joins; one stop
    CHECK(r.stops == 1);
  }
}

struct FakeObserver final : ClientEvents, FrameSink {
  std::mutex m; std::condition_variable cv;
  MeetingState state = MeetingState::Idle; bool self_sharing = false; int share_frames = 0, share_ends = 0;
  uint32_t width = 0;
  void on_state(MeetingState s, const std::string&) override { std::lock_guard l(m); state = s; cv.notify_all(); }
  void on_participants(const std::vector<Participant>& all) override {
    std::lock_guard l(m); for (const auto& p : all) if (p.is_self) self_sharing = p.sharing; cv.notify_all();
  }
  void on_active_speaker(UserId) override {}
  void on_chat(const ChatMessage&) override {}
  void on_ai_companion(bool, const std::string&) override {}
  void on_error(const std::string&) override {}
  void on_frame(UserId user, StreamKind kind, const Frame& f) override {
    if (user == 1 && kind == StreamKind::Share) { std::lock_guard l(m); ++share_frames; width = f.width; cv.notify_all(); }
  }
  void on_stream_end(UserId user, StreamKind kind) override {
    if (user == 1 && kind == StreamKind::Share) { std::lock_guard l(m); ++share_ends; cv.notify_all(); }
  }
};

static void fake_share() {
  FakeObserver o;
  auto client = make_fake_client();
  client->set_events(&o); client->set_frame_sink(&o);
  JoinParams join; join.meeting_number = "123456789"; join.display_name = "Tester";
  client->join(join);
  auto wait = [&](auto pred) { std::unique_lock l(o.m); return o.cv.wait_for(l, std::chrono::seconds(5), pred); };
  CHECK(wait([&] { return o.state == MeetingState::InMeeting; }));
  client->start_share_screen();
  CHECK(wait([&] { return o.self_sharing; }));
  // Local capture is delivered automatically; no SDK-style subscription.
  CHECK(wait([&] { return o.share_frames >= 5; }));
  CHECK(o.width == 1280);
  client->stop_share();
  CHECK(wait([&] { return !o.self_sharing && o.share_ends == 1; }));
  int stopped_frames;
  { std::lock_guard l(o.m); stopped_frames = o.share_frames; }
  { std::unique_lock l(o.m); CHECK(!o.cv.wait_for(l, std::chrono::milliseconds(150), [&] { return o.share_frames != stopped_frames; })); }
  client->start_share_source(make_test_pattern(640, 360, 15));
  CHECK(wait([&] { return o.share_frames >= stopped_frames + 3; }));
  CHECK(o.width == 640);
  client->leave();
  CHECK(wait([&] { return o.state == MeetingState::Ended && o.share_ends == 2; }));
  client->set_frame_sink(nullptr); client->set_events(nullptr);
}

int main() {
  resize_equivalence();
  share_sizes();
  conversion();
  downscale();
  helpers();
  lifecycle();
  fake_share();
  if (failures) { std::cerr << failures << " portal capture check(s) failed\n"; return 1; }
  std::cout << "Portal capture: conversion, share size caps, fractional/2x downscale, portal helpers, throttle, lifecycle and fake share passed\n";
  return 0;
}
