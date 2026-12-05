#include <pthread.h>
// xdg-desktop-portal ScreenCast: CreateSession -> SelectSources -> Start ->
// OpenPipeWireRemote, then a libpipewire input stream on the chosen node.
// https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html
#include "portal_capture.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/buffers.h>
#include <spa/buffer/meta.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <vector>

namespace zc {
namespace capture_detail {

ShareSize select_share_size(uint32_t width, uint32_t height, uint32_t max_width, uint32_t max_height) {
  width &= ~1u; height &= ~1u;
  if (!width || !height || max_width == 1 || max_height == 1) return {};
  // Rational arithmetic avoids a floating-point roundoff losing two pixels.
  uint64_t numerator = 1, denominator = 1;
  if (max_width && width > max_width) { numerator = max_width; denominator = width; }
  if (max_height && uint64_t(height) * numerator > uint64_t(max_height) * denominator) {
    numerator = max_height; denominator = height;
  }
  return {std::max(2u, uint32_t(width * numerator / denominator) & ~1u),
          std::max(2u, uint32_t(height * numerator / denominator) & ~1u)};
}
uint32_t parse_share_max_width(const std::string& value) {
  uint32_t width = 0;
  const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), width);
  if (ec != std::errc{} || end != value.data() + value.size() || width < 2 || width > 8192)
    throw std::invalid_argument("ZC_SHARE_MAX_WIDTH / --max-width must be an integer in 2..8192");
  return width;
}
PortalCaptureOptions share_capture_options() {
  PortalCaptureOptions options;
  if (const char* value = std::getenv("ZC_SHARE_MAX_WIDTH")) options.max_width = parse_share_max_width(value);
  return options;
}
namespace {
void resize_plane(const uint8_t* src, uint32_t sw, uint32_t sh, uint8_t* dst, uint32_t dw, uint32_t dh) {
  if (sw == dw && sh == dh) { std::copy_n(src, size_t(sw) * sh, dst); return; }
  // Precompute horizontal coordinates once per plane, not per output pixel.
  // Scratch capacity is reused on the PipeWire thread; pixels remain doubles
  // until the final rounding, preserving the original bilinear result.
  struct Column { uint32_t left, right; double weight; };
  thread_local std::vector<Column> columns;
  columns.resize(dw);
  for (uint32_t x = 0; x < dw; ++x) {
    const double sx = std::clamp((x + 0.5) * sw / dw - 0.5, 0.0, double(sw - 1));
    const auto x0 = uint32_t(sx);
    columns[x] = {x0, std::min(x0 + 1, sw - 1), sx - x0};
  }
  for (uint32_t y = 0; y < dh; ++y) {
    const double sy = std::clamp((y + 0.5) * sh / dh - 0.5, 0.0, double(sh - 1));
    const auto y0 = uint32_t(sy), y1 = std::min(y0 + 1, sh - 1);
    const double fy = sy - y0;
    const auto* a = src + size_t(y0) * sw;
    const auto* b = src + size_t(y1) * sw;
    auto* out = dst + size_t(y) * dw;
    for (uint32_t x = 0; x < dw; ++x) {
      const auto& c = columns[x];
      const double top = a[c.left] * (1 - c.weight) + a[c.right] * c.weight;
      const double bottom = b[c.left] * (1 - c.weight) + b[c.right] * c.weight;
      // Non-negative interpolation is in [0,255]: +0.5 then truncate is lround.
      out[x] = uint8_t(top * (1 - fy) + bottom * fy + 0.5);
    }
  }
}
}
void resize_i420(const uint8_t* src, ShareSize input, uint8_t* dst, ShareSize output) {
  const size_t in_pixels = size_t(input.width) * input.height, out_pixels = size_t(output.width) * output.height;
  resize_plane(src, input.width, input.height, dst, output.width, output.height);
  resize_plane(src + in_pixels, input.width / 2, input.height / 2, dst + out_pixels, output.width / 2, output.height / 2);
  resize_plane(src + in_pixels * 5 / 4, input.width / 2, input.height / 2,
               dst + out_pixels * 5 / 4, output.width / 2, output.height / 2);
}

std::string request_path(const std::string& unique_name, const std::string& token) {
  std::string sender = unique_name.starts_with(':') ? unique_name.substr(1) : unique_name;
  std::replace(sender.begin(), sender.end(), '.', '_');
  return "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;
}

StreamChoice parse_start_results(GVariant* results) {
  StreamChoice choice;
  if (!results || !g_variant_is_of_type(results, G_VARIANT_TYPE_VARDICT)) return choice;
  GVariant* streams = g_variant_lookup_value(results, "streams", G_VARIANT_TYPE("a(ua{sv})"));
  if (!streams) return choice;
  if (g_variant_n_children(streams) > 0) {
    GVariant* props = nullptr;
    g_variant_get_child(streams, 0, "(u@a{sv})", &choice.node_id, &props);
    g_variant_lookup(props, "source_type", "u", &choice.source_type);
    g_variant_lookup(props, "size", "(ii)", &choice.width, &choice.height);
    g_variant_unref(props);
    choice.ok = true;
  }
  g_variant_unref(streams);
  return choice;
}

void rgbx_to_i420(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, bool bgr_order, uint8_t* dst) {
  // BT.601 limited range, 8-bit fixed point; chroma from the 2x2 average.
  uint8_t* Y = dst;
  uint8_t* U = dst + size_t(w) * h;
  uint8_t* V = U + size_t(w / 2) * (h / 2);
  const int ri = bgr_order ? 2 : 0, bi = bgr_order ? 0 : 2;
  for (uint32_t row = 0; row < h; row += 2) {
    const uint8_t* s0 = src + size_t(row) * stride;
    const uint8_t* s1 = s0 + stride;
    uint8_t* y0 = Y + size_t(row) * w;
    uint8_t* y1 = y0 + w;
    uint8_t* u = U + size_t(row / 2) * (w / 2);
    uint8_t* v = V + size_t(row / 2) * (w / 2);
    for (uint32_t x = 0; x < w; x += 2) {
      int r = 0, g = 0, b = 0;
      auto luma = [&](const uint8_t* p, uint8_t* out) {
        const int R = p[ri], G = p[1], B = p[bi];
        *out = uint8_t(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
        r += R; g += G; b += B;
      };
      luma(s0 + x * 4, y0 + x); luma(s0 + x * 4 + 4, y0 + x + 1);
      luma(s1 + x * 4, y1 + x); luma(s1 + x * 4 + 4, y1 + x + 1);
      r = (r + 2) >> 2; g = (g + 2) >> 2; b = (b + 2) >> 2;
      u[x / 2] = uint8_t(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
      v[x / 2] = uint8_t(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
    }
  }
}

void rgbx_to_i420_half(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, bool bgr_order, uint8_t* dst) {
  const uint32_t ow = w / 2, oh = h / 2;
  uint8_t* Y = dst;
  uint8_t* U = dst + size_t(ow) * oh;
  uint8_t* V = U + size_t(ow / 2) * (oh / 2);
  const int ri = bgr_order ? 2 : 0, bi = bgr_order ? 0 : 2;
  for (uint32_t row = 0; row < oh; row += 2) {
    const uint8_t* s[4];
    for (int i = 0; i < 4; ++i) s[i] = src + size_t(row * 2 + i) * stride;
    uint8_t* y0 = Y + size_t(row) * ow;
    uint8_t* y1 = y0 + ow;
    uint8_t* u = U + size_t(row / 2) * (ow / 2);
    uint8_t* v = V + size_t(row / 2) * (ow / 2);
    for (uint32_t x = 0; x < ow; x += 2) {
      int r = 0, g = 0, b = 0;
      // One output pixel from the 2x2 block at source rows (a, a+1), column sx.
      auto luma = [&](const uint8_t* a, const uint8_t* c, uint32_t sx, uint8_t* out) {
        const uint8_t* p0 = a + sx * 4; const uint8_t* p1 = c + sx * 4;
        const int R = (p0[ri] + p0[4 + ri] + p1[ri] + p1[4 + ri] + 2) >> 2;
        const int G = (p0[1] + p0[5] + p1[1] + p1[5] + 2) >> 2;
        const int B = (p0[bi] + p0[4 + bi] + p1[bi] + p1[4 + bi] + 2) >> 2;
        *out = uint8_t(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
        r += R; g += G; b += B;
      };
      luma(s[0], s[1], x * 2, y0 + x); luma(s[0], s[1], x * 2 + 2, y0 + x + 1);
      luma(s[2], s[3], x * 2, y1 + x); luma(s[2], s[3], x * 2 + 2, y1 + x + 1);
      r = (r + 2) >> 2; g = (g + 2) >> 2; b = (b + 2) >> 2;
      u[x / 2] = uint8_t(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
      v[x / 2] = uint8_t(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
    }
  }
}

void halve_plane(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, uint8_t* dst) {
  const uint32_t ow = w / 2, oh = h / 2;
  for (uint32_t row = 0; row < oh; ++row) {
    const uint8_t* a = src + size_t(row * 2) * stride;
    const uint8_t* b = a + stride;
    uint8_t* out = dst + size_t(row) * ow;
    for (uint32_t x = 0; x < ow; ++x) out[x] = uint8_t((a[x * 2] + a[x * 2 + 1] + b[x * 2] + b[x * 2 + 1] + 2) >> 2);
  }
}

void i420_to_rgb(const Frame& f, uint8_t* rgb) {
  auto clamp = [](int value) { return uint8_t(std::clamp(value, 0, 255)); };
  for (uint32_t row = 0; row < f.height; ++row)
    for (uint32_t x = 0; x < f.width; ++x) {
      const int c = f.y[row * f.y_stride + x] - 16;
      const int d = f.u[(row / 2) * f.uv_stride + x / 2] - 128;
      const int e = f.v[(row / 2) * f.uv_stride + x / 2] - 128;
      uint8_t* out = rgb + (size_t(row) * f.width + x) * 3;
      out[0] = clamp((298 * c + 409 * e + 128) >> 8);
      out[1] = clamp((298 * c - 100 * d - 208 * e + 128) >> 8);
      out[2] = clamp((298 * c + 516 * d + 128) >> 8);
    }
}

}  // namespace capture_detail

namespace {
using namespace capture_detail;
constexpr const char* kPortal = "org.freedesktop.portal.Desktop";
constexpr const char* kPath = "/org/freedesktop/portal/desktop";
constexpr const char* kScreenCast = "org.freedesktop.portal.ScreenCast";
constexpr int kCallTimeoutMs = 30000;

int64_t now_us() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
const char* format_name(uint32_t format) {
  switch (format) {
    case SPA_VIDEO_FORMAT_BGRx: return "BGRx";
    case SPA_VIDEO_FORMAT_BGRA: return "BGRA";
    case SPA_VIDEO_FORMAT_RGBx: return "RGBx";
    case SPA_VIDEO_FORMAT_RGBA: return "RGBA";
    case SPA_VIDEO_FORMAT_I420: return "I420";
    default: return nullptr;
  }
}
std::string take_error(GError* error) {
  std::string message = error && error->message ? error->message : "unknown error";
  if (error) g_error_free(error);
  return message;
}
}  // namespace

struct PortalCapture::Impl {
  enum class Step { CreateSession, SelectSources, Start };
  CaptureSink& sink;
  PortalCaptureOptions options;
  GMainContext* context = g_main_context_new();
  GMainLoop* loop = g_main_loop_new(context, FALSE);
  GCancellable* cancel = g_cancellable_new();
  std::thread thread;
  std::atomic<bool> started{false};

  // Portal state; touched only on the portal (GLib) thread.
  GDBusConnection* bus = nullptr;
  std::string session, request;
  guint request_sub = 0, session_sub = 0, portal_watch = 0, backend_watch = 0;
  GSource* picker_deadline = nullptr;
  unsigned pending_calls = 0;
  bool backend_seen = false;
  Step step = Step::CreateSession;
  unsigned tokens = 0;
  uint32_t cursor_mode = 0;
  bool finished = false, portal_seen = false;
  StreamChoice chosen;

  // PipeWire state; after start only touched on the PipeWire thread.
  pw_thread_loop* pw_loop = nullptr;
  pw_context* pw_ctx = nullptr;
  pw_core* core = nullptr;
  pw_stream* stream = nullptr;
  spa_hook core_listener{}, stream_listener{};
  pw_core_events core_events{};
  pw_stream_events stream_events{};
  spa_video_info_raw raw{};
  bool negotiated = false, streaming = false, warned_unmapped = false;
  std::vector<uint8_t> i420;    // delivered frame
  std::vector<uint8_t> native;  // full-size I420 input staging when halving
  std::vector<uint8_t> converted; // fused 2x conversion before fractional resize
  ShareSize output;
  bool halve = false;
  FrameThrottle throttle;

  Impl(CaptureSink& s, PortalCaptureOptions o) : sink(s), options(o), throttle(o.max_fps) {}
  ~Impl() {
    g_object_unref(cancel);
    g_main_loop_unref(loop);
    g_main_context_unref(context);
  }

  // ---- thread plumbing -------------------------------------------------
  void run() {
    pthread_setname_np(pthread_self(), "zc-portal");
    g_main_context_push_thread_default(context);
    begin();
    if (!finished) g_main_loop_run(loop);
    // Cancelled async call completions still own this Impl. Drain before join.
    while (pending_calls) g_main_context_iteration(context, TRUE);
    g_main_context_pop_thread_default(context);
  }
  void request_stop() {
    g_cancellable_cancel(cancel);
    // Always deferred, even on the portal thread, so a stop() from a callback
    // never tears the connection down underneath the running handler.
    GSource* idle = g_idle_source_new();
    g_source_set_callback(idle, [](gpointer self) -> gboolean {
      auto* impl = static_cast<Impl*>(self);
      impl->finish(impl->chosen.ok ? "Screen share stopped" : "Screen share cancelled", false);
      return G_SOURCE_REMOVE;
    }, this, nullptr);
    g_source_attach(idle, context);
    g_source_unref(idle);
  }
  struct Finish { Impl* self; std::string reason; bool error; };
  void post_finish(std::string reason, bool error) {  // from the PipeWire thread
    g_main_context_invoke_full(context, G_PRIORITY_DEFAULT, [](gpointer data) -> gboolean {
      auto* f = static_cast<Finish*>(data); f->self->finish(f->reason, f->error); return G_SOURCE_REMOVE;
    }, new Finish{this, std::move(reason), error}, [](gpointer data) { delete static_cast<Finish*>(data); });
  }
  void finish(std::string reason, bool error) {
    if (finished) return;
    finished = true;
    if (g_cancellable_is_cancelled(cancel)) { reason = chosen.ok ? "Screen share stopped" : "Screen share cancelled"; error = false; }  // stop() raced a call
    g_cancellable_cancel(cancel);
    clear_deadline();
    stop_pipewire();
    if (bus) {
      if (portal_watch) g_bus_unwatch_name(portal_watch);
      if (backend_watch) g_bus_unwatch_name(backend_watch);
      if (request_sub) g_dbus_connection_signal_unsubscribe(bus, request_sub);
      if (session_sub) g_dbus_connection_signal_unsubscribe(bus, session_sub);
      if (!request.empty()) close_object(request, "org.freedesktop.portal.Request");
      if (!session.empty()) close_object(session, "org.freedesktop.portal.Session");
      // Flush Close messages before dropping our private bus owner. Neither
      // Close waits for a blocked xdph picker; owner loss also closes sessions.
      g_dbus_connection_flush_sync(bus, nullptr, nullptr);
      g_dbus_connection_close_sync(bus, nullptr, nullptr);
      g_object_unref(bus); bus = nullptr;
    }
    sink.on_capture_status("portal capture -> Idle: " + reason);
    sink.on_capture_stopped(reason, error);
    g_main_loop_quit(loop);
  }
  void clear_deadline() {
    if (picker_deadline) { g_source_destroy(picker_deadline); g_source_unref(picker_deadline); picker_deadline=nullptr; }
  }
  void close_object(const std::string& path, const char* iface) {
    sink.on_capture_status(std::string("portal closing ") + iface);
    GDBusMessage* message=g_dbus_message_new_method_call(kPortal,path.c_str(),iface,"Close");
    g_dbus_message_set_flags(message,G_DBUS_MESSAGE_FLAGS_NO_REPLY_EXPECTED);
    g_dbus_connection_send_message(bus,message,G_DBUS_SEND_MESSAGE_FLAGS_NONE,nullptr,nullptr);
    g_object_unref(message);
  }

  // ---- portal ----------------------------------------------------------
  uint32_t read_property(const char* name, uint32_t fallback) {
    GVariant* reply = g_dbus_connection_call_sync(bus, kPortal, kPath, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", kScreenCast, name), G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE,
        kCallTimeoutMs, cancel, nullptr);
    if (!reply) return fallback;
    GVariant* value = nullptr; g_variant_get(reply, "(v)", &value);
    uint32_t result = fallback;
    if (g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32)) result = g_variant_get_uint32(value);
    g_variant_unref(value); g_variant_unref(reply);
    return result;
  }
  void begin() {
    GError* error = nullptr;
    gchar* address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, cancel, &error);
    if (!address) { finish("No D-Bus session bus: " + take_error(error), true); return; }
    bus = g_dbus_connection_new_for_address_sync(address, GDBusConnectionFlags(
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, cancel, &error);
    g_free(address);
    if (!bus) { finish("Cannot connect to the D-Bus session bus: " + take_error(error), true); return; }
    // A restarted portal drops pending requests without a Response; fail fast.
    portal_watch = g_bus_watch_name_on_connection(bus, kPortal, G_BUS_NAME_WATCHER_FLAGS_NONE,
        [](GDBusConnection*, const gchar*, const gchar*, gpointer self) { static_cast<Impl*>(self)->portal_seen = true; },
        [](GDBusConnection*, const gchar*, gpointer self) {
          auto* impl = static_cast<Impl*>(self);
          if (!impl->portal_seen) return;  // D-Bus activation has not happened yet
          impl->request.clear(); impl->session.clear();
          impl->finish("xdg-desktop-portal left the session bus (portal restarted or crashed)", true);
        }, this, nullptr);
    backend_watch = g_bus_watch_name_on_connection(bus, "org.freedesktop.impl.portal.desktop.hyprland", G_BUS_NAME_WATCHER_FLAGS_NONE,
        [](GDBusConnection*, const gchar*, const gchar*, gpointer self) { static_cast<Impl*>(self)->backend_seen = true; },
        [](GDBusConnection*, const gchar*, gpointer self) {
          auto* impl = static_cast<Impl*>(self);
          if (impl->backend_seen) impl->finish("Screen share portal backend restarted", true);
        }, this, nullptr);
    if (options.picker_timeout_seconds) {
      picker_deadline = g_timeout_source_new_seconds(options.picker_timeout_seconds);
      g_source_set_callback(picker_deadline, [](gpointer self) -> gboolean {
        static_cast<Impl*>(self)->finish("Screen share picker timed out", false); return G_SOURCE_REMOVE;
      }, this, nullptr);
      g_source_attach(picker_deadline, context);
    }
    const uint32_t version = read_property("version", 0);
    if (!version) { finish("xdg-desktop-portal ScreenCast interface is unavailable", true); return; }
    const uint32_t sources = read_property("AvailableSourceTypes", 1);
    const uint32_t cursors = read_property("AvailableCursorModes", 0);
    cursor_mode = version >= 2 ? ((cursors & 2) ? 2 : (cursors & 1) ? 1 : 0) : 0;
    uint32_t types = (options.allow_windows ? 3u : 1u) & sources;
    if (!types) types = sources & 1 ? 1 : sources;
    sink.on_capture_status("portal ScreenCast v" + std::to_string(version) + " sources=" +
        std::to_string(sources) + " cursor_modes=" + std::to_string(cursors));
    select_types = types;
    step = Step::CreateSession;
    GVariantBuilder opts; g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&opts, "{sv}", "session_handle_token", g_variant_new_string(next_token().c_str()));
    call("CreateSession", opts, [](GVariantBuilder* o) { return g_variant_new("(a{sv})", o); });
  }
  uint32_t select_types = 1;
  std::string next_token() { return "omaroom" + std::to_string(getpid()) + "_" + std::to_string(++tokens); }
  template<class Pack> void call(const char* method, GVariantBuilder& opts, Pack pack) {
    const std::string token = next_token();
    g_variant_builder_add(&opts, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
    subscribe_response(request_path(g_dbus_connection_get_unique_name(bus), token));
    // xdph can hold SelectSources for the entire picker lifetime. Do not
    // block our context: Response, Closed, owner-loss and stop must dispatch.
    struct Call { Impl* self; std::string method, path; };
    ++pending_calls;
    g_dbus_connection_call(bus, kPortal, kPath, kScreenCast, method, pack(&opts),
        G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE,
        int(options.picker_timeout_seconds ? options.picker_timeout_seconds * 1000 : 600000), cancel,
        [](GObject* connection, GAsyncResult* result, gpointer data) {
          std::unique_ptr<Call> call(static_cast<Call*>(data));
          auto* impl=call->self;
          --impl->pending_calls;
          GError* error=nullptr;
          GVariant* reply=g_dbus_connection_call_finish(G_DBUS_CONNECTION(connection),result,&error);
          if (!impl->finished && impl->request==call->path) {
            if (!reply) impl->finish("Portal " + call->method + " failed: " + take_error(error),true);
            else {
              const gchar* handle=nullptr; g_variant_get(reply,"(&o)",&handle);
              if (impl->request!=handle) impl->subscribe_response(handle);
              impl->sink.on_capture_status("portal " + call->method + " accepted; awaiting response");
            }
          } else if (error) g_error_free(error);
          if (reply) g_variant_unref(reply);
        }, new Call{this,method,request});
  }
  void subscribe_response(const std::string& path) {
    if (request_sub) g_dbus_connection_signal_unsubscribe(bus, request_sub);
    request = path;
    request_sub = g_dbus_connection_signal_subscribe(bus, kPortal, "org.freedesktop.portal.Request", "Response",
        path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE, &Impl::on_response_signal, this, nullptr);
  }
  static void on_response_signal(GDBusConnection*, const gchar*, const gchar* path, const gchar*, const gchar*,
                                 GVariant* parameters, gpointer self) {
    auto* impl=static_cast<Impl*>(self);
    if (impl->request==path) impl->on_response(parameters);
  }
  static void on_session_closed(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*,
                                GVariant*, gpointer self) {
    auto* impl = static_cast<Impl*>(self);
    impl->session.clear();
    impl->finish(impl->chosen.ok ? "Screen share ended from the portal" : "Screen share cancelled (portal session closed)", false);
  }
  void on_response(GVariant* parameters) {
    if (finished) return;
    g_dbus_connection_signal_unsubscribe(bus, request_sub); request_sub = 0; request.clear();
    guint32 code = 2; GVariant* results = nullptr;
    g_variant_get(parameters, "(u@a{sv})", &code, &results);
    struct Unref { GVariant* v; ~Unref() { if (v) g_variant_unref(v); } } guard{results};
    const char* names[] = {"CreateSession", "SelectSources", "Start"};
    sink.on_capture_status(std::string("portal ") + names[int(step)] + " Response=" + std::to_string(code));
    if (code == 1) { finish("Screen share cancelled in the portal picker", false); return; }
    if (code != 0) { finish(std::string("Portal ") + names[int(step)] + " failed (response " + std::to_string(code) + ")", true); return; }
    switch (step) {
      case Step::CreateSession: {
        const gchar* handle = nullptr;
        if (!g_variant_lookup(results, "session_handle", "&s", &handle) &&
            !g_variant_lookup(results, "session_handle", "&o", &handle)) { finish("Portal returned no session handle", true); return; }
        session = handle;
        session_sub = g_dbus_connection_signal_subscribe(bus, kPortal, "org.freedesktop.portal.Session", "Closed",
            session.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE, &Impl::on_session_closed, this, nullptr);
        step = Step::SelectSources;
        GVariantBuilder opts; g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&opts, "{sv}", "types", g_variant_new_uint32(select_types));
        g_variant_builder_add(&opts, "{sv}", "multiple", g_variant_new_boolean(FALSE));
        if (cursor_mode) g_variant_builder_add(&opts, "{sv}", "cursor_mode", g_variant_new_uint32(cursor_mode));
        const std::string s = session;
        call("SelectSources", opts, [&s](GVariantBuilder* o) { return g_variant_new("(oa{sv})", s.c_str(), o); });
        // xdph shows its picker during SelectSources; other backends during Start.
        if (!finished) sink.on_capture_status("portal picker shown; waiting for the user to choose a source");
        break;
      }
      case Step::SelectSources: {
        step = Step::Start;
        GVariantBuilder opts; g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
        const std::string s = session;
        call("Start", opts, [&s](GVariantBuilder* o) { return g_variant_new("(osa{sv})", s.c_str(), "", o); });
        break;
      }
      case Step::Start:
        clear_deadline();
        chosen = parse_start_results(results);
        if (!chosen.ok) { finish("Portal Start returned no streams", true); return; }
        sink.on_capture_status("portal selected node " + std::to_string(chosen.node_id) + " source_type=" +
            std::to_string(chosen.source_type) + " size=" + std::to_string(chosen.width) + "x" + std::to_string(chosen.height));
        open_remote();
        break;
    }
  }
  void open_remote() {
    GVariantBuilder opts; g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    GUnixFDList* fds = nullptr; GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_with_unix_fd_list_sync(bus, kPortal, kPath, kScreenCast,
        "OpenPipeWireRemote", g_variant_new("(oa{sv})", session.c_str(), &opts), G_VARIANT_TYPE("(h)"),
        G_DBUS_CALL_FLAGS_NONE, kCallTimeoutMs, nullptr, &fds, cancel, &error);
    if (!reply) { finish("Portal OpenPipeWireRemote failed: " + take_error(error), true); return; }
    gint32 index = -1; g_variant_get(reply, "(h)", &index); g_variant_unref(reply);
    const int fd = fds ? g_unix_fd_list_get(fds, index, &error) : -1;
    if (fds) g_object_unref(fds);
    if (fd < 0) { finish("Portal returned no PipeWire fd: " + take_error(error), true); return; }
    start_pipewire(fd);
  }

  // ---- PipeWire --------------------------------------------------------
  void start_pipewire(int fd) {
    pw_init(nullptr, nullptr);
    pw_loop = pw_thread_loop_new("zc-share", nullptr);
    pw_ctx = pw_loop ? pw_context_new(pw_thread_loop_get_loop(pw_loop), nullptr, 0) : nullptr;
    if (!pw_ctx || pw_thread_loop_start(pw_loop) < 0) { close(fd); finish("Cannot start the PipeWire loop", true); return; }
    pw_thread_loop_lock(pw_loop);
    core = pw_context_connect_fd(pw_ctx, fd, nullptr, 0);  // owns fd
    if (!core) { pw_thread_loop_unlock(pw_loop); finish("Cannot connect to the portal PipeWire remote", true); return; }
    core_events.version = PW_VERSION_CORE_EVENTS;
    core_events.error = [](void* self, uint32_t id, int, int res, const char* message) {
      if (id == PW_ID_CORE) static_cast<Impl*>(self)->post_finish(std::string("PipeWire error: ") +
          (message ? message : "") + " (" + spa_strerror(res) + ")", true);
    };
    pw_core_add_listener(core, &core_listener, &core_events, this);
    stream = pw_stream_new(core, "Omaroom screen share", pw_properties_new(PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", nullptr));
    if (!stream) { pw_thread_loop_unlock(pw_loop); finish("Cannot create the PipeWire stream", true); return; }
    stream_events.version = PW_VERSION_STREAM_EVENTS;
    stream_events.state_changed = [](void* self, pw_stream_state, pw_stream_state state, const char* error) {
      static_cast<Impl*>(self)->on_state(state, error);
    };
    stream_events.param_changed = [](void* self, uint32_t id, const spa_pod* param) {
      static_cast<Impl*>(self)->on_param(id, param);
    };
    stream_events.process = [](void* self) { static_cast<Impl*>(self)->on_process(); };
    pw_stream_add_listener(stream, &stream_listener, &stream_events, this);

    uint8_t buffer[2048]; spa_pod_builder b{}; spa_pod_builder_init(&b, buffer, sizeof buffer);
    const spa_pod* params[2] = {format_param(b, true), format_param(b, false)};
    const int result = pw_stream_connect(stream, PW_DIRECTION_INPUT, chosen.node_id,
        pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 2);
    pw_thread_loop_unlock(pw_loop);
    if (result < 0) finish(std::string("pw_stream_connect failed: ") + spa_strerror(result), true);
  }
  const spa_pod* format_param(spa_pod_builder& b, bool limit_rate) {
    spa_rectangle size_def{uint32_t(std::max(chosen.width, 1)), uint32_t(std::max(chosen.height, 1))};
    spa_rectangle size_min{1, 1}, size_max{16384, 16384};
    spa_fraction rate_zero{0, 1}, rate_one{1, 1}, rate_max{options.max_fps ? options.max_fps : 15, 1};
    spa_pod_frame frame{};
    spa_pod_builder_push_object(&b, &frame, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(&b, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(6, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx,
            SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA, SPA_VIDEO_FORMAT_I420),
        SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&size_def, &size_min, &size_max), 0);
    if (limit_rate) spa_pod_builder_add(&b,
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&rate_zero, &rate_zero, &rate_max),
        SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_CHOICE_RANGE_Fraction(&rate_max, &rate_one, &rate_max), 0);
    return static_cast<const spa_pod*>(spa_pod_builder_pop(&b, &frame));
  }
  void stop_pipewire() {
    if (!pw_loop) return;
    pw_thread_loop_stop(pw_loop);  // joins the PipeWire thread: no more callbacks
    if (stream) { pw_stream_destroy(stream); stream = nullptr; }
    if (core) { pw_core_disconnect(core); core = nullptr; }
    if (pw_ctx) { pw_context_destroy(pw_ctx); pw_ctx = nullptr; }
    pw_thread_loop_destroy(pw_loop); pw_loop = nullptr;
  }
  void on_state(pw_stream_state state, const char* error) {
    sink.on_capture_status(std::string("pipewire stream ") + pw_stream_state_as_string(state));
    if (state == PW_STREAM_STATE_STREAMING) streaming = true;
    else if (state == PW_STREAM_STATE_ERROR) post_finish(std::string("PipeWire stream error: ") + (error ? error : ""), true);
    else if (state == PW_STREAM_STATE_UNCONNECTED && (streaming || negotiated)) post_finish("Screen share stream ended", false);
  }
  void on_param(uint32_t id, const spa_pod* param) {
    if (id != SPA_PARAM_Format || !param) return;
    uint32_t media_type = 0, media_subtype = 0;
    spa_video_info_raw info{};
    if (spa_format_parse(param, &media_type, &media_subtype) < 0 || media_type != SPA_MEDIA_TYPE_video ||
        media_subtype != SPA_MEDIA_SUBTYPE_raw || spa_format_video_raw_parse(param, &info) < 0 ||
        !format_name(info.format) || info.size.width < 2 || info.size.height < 2) {
      post_finish("PipeWire negotiated an unsupported video format", true); return;
    }
    raw = info; negotiated = true;
    output = select_share_size(raw.size.width, raw.size.height, options.max_width, options.max_height);
    if (!output.width || !output.height) { negotiated = false; post_finish("Invalid screen share size cap", true); return; }
    // Retain the fast fused RGB->I420 2x box filter, then resize the I420 planes
    // fractionally. Crop at most three source-edge pixels to keep chroma even.
    halve = (raw.size.width & ~3u) / 2 >= output.width && (raw.size.height & ~3u) / 2 >= output.height;
    const uint32_t w = raw.size.width & (halve ? ~3u : ~1u), h = raw.size.height & (halve ? ~3u : ~1u);
    const uint32_t cw = halve ? w / 2 : w, ch = halve ? h / 2 : h;
    native.resize(raw.format == SPA_VIDEO_FORMAT_I420 && halve ? size_t(w) * h * 3 / 2 : 0);
    converted.resize(cw != output.width || ch != output.height ? size_t(cw) * ch * 3 / 2 : 0);
    i420.resize(size_t(output.width) * output.height * 3 / 2);

    uint8_t buffer[512]; spa_pod_builder b{}; spa_pod_builder_init(&b, buffer, sizeof buffer);
    spa_pod_frame frame{};
    spa_pod_builder_push_object(&b, &frame, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers);
    spa_pod_builder_add(&b, SPA_PARAM_BUFFERS_dataType,
        SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)), 0);
    const spa_pod* buffers = static_cast<const spa_pod*>(spa_pod_builder_pop(&b, &frame));
    spa_pod_builder_push_object(&b, &frame, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta);
    spa_pod_builder_add(&b, SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
        SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_header)), 0);
    const spa_pod* meta = static_cast<const spa_pod*>(spa_pod_builder_pop(&b, &frame));
    const spa_pod* params[2] = {buffers, meta};
    pw_stream_update_params(stream, params, 2);

    CaptureInfo out;
    out.width = raw.size.width; out.height = raw.size.height; out.format = format_name(raw.format);
    out.framerate_num = raw.framerate.num; out.framerate_den = raw.framerate.denom;
    out.max_framerate_num = raw.max_framerate.num; out.max_framerate_den = raw.max_framerate.denom;
    out.node_id = chosen.node_id; out.source_type = chosen.source_type;
    out.cursor_mode = cursor_mode == 2 ? "embedded" : cursor_mode == 1 ? "hidden" : "portal default";
    out.frame_width = output.width; out.frame_height = output.height;
    sink.on_capture_format(out);
  }
  void on_process() {
    pw_buffer* latest = nullptr;
    while (pw_buffer* next = pw_stream_dequeue_buffer(stream)) {  // keep only the newest
      if (latest) pw_stream_queue_buffer(stream, latest);
      latest = next;
    }
    if (!latest) return;
    deliver(latest->buffer);
    pw_stream_queue_buffer(stream, latest);
  }
  void deliver(spa_buffer* buffer) {
    if (!negotiated || !buffer || buffer->n_datas < 1) return;
    auto* header = static_cast<spa_meta_header*>(spa_buffer_find_meta_data(buffer, SPA_META_Header, sizeof(spa_meta_header)));
    if (header && (header->flags & SPA_META_HEADER_FLAG_CORRUPTED)) return;
    const spa_data& d = buffer->datas[0];
    if (!d.data || !d.chunk) {
      if (!warned_unmapped) { warned_unmapped = true; sink.on_capture_status("pipewire buffer without CPU mapping skipped"); }
      return;
    }
    if (d.chunk->size == 0 || (d.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) return;  // no new damage
    const int64_t t = now_us();
    if (!throttle.accept(t)) return;
    const uint32_t w = raw.size.width & (halve ? ~3u : ~1u), h = raw.size.height & (halve ? ~3u : ~1u);
    const uint32_t ow = halve ? w / 2 : w, oh = halve ? h / 2 : h;
    const auto* base = static_cast<const uint8_t*>(d.data) + d.chunk->offset;
    const size_t available = d.maxsize > d.chunk->offset ? d.maxsize - d.chunk->offset : 0;
    uint8_t* y = converted.empty() ? i420.data() : converted.data();
    uint8_t* u = y + size_t(ow) * oh;
    uint8_t* v = u + size_t(ow / 2) * (oh / 2);
    if (raw.format == SPA_VIDEO_FORMAT_I420) {
      uint8_t* ny = halve ? native.data() : y;
      uint8_t* nu = halve ? ny + size_t(w) * h : u;
      uint8_t* nv = halve ? nu + size_t(w / 2) * (h / 2) : v;
      if (!copy_i420(buffer, base, available, w, h, ny, nu, nv)) return;
      if (halve) {
        halve_plane(ny, w, w, h, y); halve_plane(nu, w / 2, w / 2, h / 2, u); halve_plane(nv, w / 2, w / 2, h / 2, v);
      }
    } else {
      const size_t stride = d.chunk->stride > 0 ? size_t(d.chunk->stride) : size_t(raw.size.width) * 4;
      if (stride < size_t(w) * 4 || available < stride * (h - 1) + size_t(w) * 4) return;
      const bool bgr = raw.format == SPA_VIDEO_FORMAT_BGRx || raw.format == SPA_VIDEO_FORMAT_BGRA;
      if (halve) rgbx_to_i420_half(base, stride, w, h, bgr, y); else rgbx_to_i420(base, stride, w, h, bgr, y);
    }
    if (!converted.empty()) resize_i420(converted.data(), {ow, oh}, i420.data(), output);
    const auto [fw, fh] = output;
    y = i420.data(); u = y + size_t(fw) * fh; v = u + size_t(fw / 2) * (fh / 2);
    const Frame frame{fw, fh, y, u, v, fw, fw / 2, 0, t};
    sink.on_capture_frame(frame);
  }
  bool copy_i420(spa_buffer* buffer, const uint8_t* base, size_t available, uint32_t w, uint32_t h,
                 uint8_t* y, uint8_t* u, uint8_t* v) {
    auto copy = [](const uint8_t* src, size_t stride, size_t avail, uint32_t cols, uint32_t rows, uint8_t* dst) {
      if (stride < cols || avail < stride * (rows - 1) + cols) return false;
      for (uint32_t r = 0; r < rows; ++r) std::copy_n(src + r * stride, cols, dst + size_t(r) * cols);
      return true;
    };
    const auto& d = buffer->datas;
    if (buffer->n_datas >= 3) {
      for (uint32_t i = 0; i < 3; ++i) if (!d[i].data || !d[i].chunk) return false;
      auto plane = [&](uint32_t i) { return static_cast<const uint8_t*>(d[i].data) + d[i].chunk->offset; };
      auto avail = [&](uint32_t i) { return d[i].maxsize > d[i].chunk->offset ? d[i].maxsize - d[i].chunk->offset : 0; };
      return copy(plane(0), d[0].chunk->stride, avail(0), w, h, y) &&
             copy(plane(1), d[1].chunk->stride, avail(1), w / 2, h / 2, u) &&
             copy(plane(2), d[2].chunk->stride, avail(2), w / 2, h / 2, v);
    }
    const size_t ys = d[0].chunk->stride > 0 ? size_t(d[0].chunk->stride) : raw.size.width;
    const size_t cs = ys / 2, uoff = ys * raw.size.height, voff = uoff + cs * (raw.size.height / 2);
    if (available < voff) return false;
    return copy(base, ys, available, w, h, y) && copy(base + uoff, cs, available - uoff, w / 2, h / 2, u) &&
           copy(base + voff, cs, available - voff, w / 2, h / 2, v);
  }
};

PortalCapture::PortalCapture(CaptureSink& sink, PortalCaptureOptions options)
    : impl_(std::make_unique<Impl>(sink, options)) {}

PortalCapture::~PortalCapture() {
  if (impl_->started) { impl_->request_stop(); impl_->thread.join(); }
}

void PortalCapture::start() {
  if (impl_->started.exchange(true)) return;
  impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}

void PortalCapture::stop() {
  if (impl_->started) impl_->request_stop();
}

}  // namespace zc
