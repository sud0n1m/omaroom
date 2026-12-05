#pragma once
#include <memory>
#include "audio_level.h"
#include "zc/audio_source.h"
#include <string>

namespace zc::detail {
// Qt-free, separate capture stream: SDK mute has no effect. Call from one owner
// thread. PipeWire callbacks publish meter state; no UI work runs on its thread.
class MicMeter {
 public:
  MicMeter();
  ~MicMeter();
  MicMeter(const MicMeter&)=delete;
  MicMeter& operator=(const MicMeter&)=delete;
  bool start(const std::string& device_id, const std::string& device_name, bool capture_pcm=false);
  void stop();
  AudioBlock read_pcm(); // capture_pcm: converted 48 kHz mono PCM16, bounded 60 ms
  float level() const; // 0 after 300 ms without a completed audio window.
  std::string error() const;
  AudioReading reading() const;
  std::string source() const;
  bool has_audio() const;
  unsigned rate() const;
  unsigned channels() const;
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
