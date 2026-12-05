#pragma once
#include "speaking_levels.h"
#include <memory>
#include <string>
namespace zc::detail {
// Worker-owned subscription; PCM callbacks only update the thread-safe levels.
class RawAudioMeter {
 public:
  using Time=SpeakingLevels::Time;
  RawAudioMeter();
  ~RawAudioMeter();
  // Call after recording permission/start changes, audio join changes, and on
  // the 10 Hz tick. Returns one diagnostic per state/reason change, not per retry.
  std::string update(bool recording, bool voip, const std::string& recording_reason,
                     Time now=SpeakingLevels::Clock::now());
  void stop();
  SpeakingLevels levels;
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
