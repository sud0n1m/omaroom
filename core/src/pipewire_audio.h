#pragma once
// Small PipeWire helpers for audio device selection. Qt-free and SDK-free.
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace zc::detail {
struct PipeWireDefaults {
  std::string source, sink;  // node.name; empty when unset or unreadable
  bool ok=false;             // connected and read the "default" metadata
};
// One round trip to the PipeWire "default" metadata (what pactl
// get-default-source/sink report). Blocks for at most timeout_ms.
PipeWireDefaults read_pipewire_defaults(int timeout_ms=300);
// {"name":"alsa_output..."} -> "alsa_output..."; empty if malformed.
std::string default_metadata_name(const std::string& json);

// 2 s two-note chime, mono float at `rate`, peak <= 0.5, silent ends.
std::vector<float> chime_samples(unsigned rate=48000);

// Plays chime_samples() once on a PipeWire sink (node.name or object.serial).
// It proves the output device works locally, not that Zoom routes to it.
class SpeakerChime {
 public:
  SpeakerChime();
  ~SpeakerChime();
  SpeakerChime(const SpeakerChime&)=delete;
  SpeakerChime& operator=(const SpeakerChime&)=delete;
  // finished(error) runs once on the PipeWire thread: empty error on completion
  // or stop(), otherwise the reason. Returns false if the stream cannot start.
  bool start(const std::string& sink, std::function<void(const std::string&)> finished);
  void stop();
  bool playing() const;
  std::string error() const;
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
