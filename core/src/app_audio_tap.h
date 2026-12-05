#pragma once
#include "zc/share_audio.h"
#include "share_audio_mix.h"
#include <memory>
#include <string>
#include <vector>
namespace zc::detail {
struct AppAudioIdentity {
  uint32_t node = 0;
  std::string serial, name, binary, pid, media;
};
std::string audio_app_key(const AppAudioIdentity& app);
bool include_audio_app(const AppAudioIdentity& app, unsigned own_pid);
// Re-evaluated for each registry arrival: follows every stream, including two
// Spotify streams and replacement nodes, while excluding only our process.
bool follow_audio_node(const AppAudioIdentity& app, unsigned own_pid,
                       const std::vector<std::string>& selected);
// Capture every eligible node only while the sheet needs meters; otherwise
// capture selected identities, including newly arriving streams, exclusively.
bool should_tap_audio_node(const AppAudioIdentity& app, unsigned own_pid,
                           bool meter_all, const std::vector<std::string>& selected);
class AppAudioTap {
 public:
  AppAudioTap();
  ~AppAudioTap();
  bool start(const std::string& only_app={}); // filter is for isolated verification
  void stop();
  std::vector<AudioApp> apps() const;
  void select(const std::vector<std::string>& keys);
  void meter_all(bool enabled);
  void gain(float db);
  ShareAudioBlock read(); // Mix once per 10 ms on client worker.
  ShareAudioState state() const;
  std::string error() const;
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
