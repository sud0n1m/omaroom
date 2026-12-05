#pragma once
#include "app_audio_tap.h"
#include "mic_meter.h"
#include "mic_mix.h"
#include <chrono>
namespace zc::detail {
// Worker-owned source retained until leave, including when music is unticked.
class MicMixSource final : public AudioSource {
 public:
  explicit MicMixSource(AppAudioTap& apps):apps_(apps),tone_(make_mic_tone(440,-23)) {}
  void microphone(const std::string& id,const std::string& name);
  void music(bool enabled,bool tone) { music_=enabled; test_tone_=tone; }
  void render(uint64_t first,AudioBlock& pcm) override;
  std::string error() const;
  float level() const { return level_; }
 private:
  AppAudioTap& apps_;
  MicMeter mic_;
  std::shared_ptr<AudioSource> tone_;
  std::string mic_id_;
  bool music_=false,test_tone_=false;
  float level_=0;
  std::chrono::steady_clock::time_point next_retry_{},started_=std::chrono::steady_clock::now();
};
}
