#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace zc {
// One 10 ms block: interleaved little-endian PCM16, 48 kHz stereo.
using ShareAudioBlock = std::array<int16_t, 960>;
struct AudioApp {
  std::string key, name, media;
  float level = 0;
  bool active = false;
  bool operator==(const AudioApp&) const = default;
};
struct ShareAudioState {
  std::vector<std::string> apps;
  bool sending = false;
  bool missing = false;
  float left = 0, right = 0; // post-gain dBFS mapped [-60,0] -> [0,1]
  float gain_db = 0;
  unsigned silent_seconds = 0;
  std::string error;
  bool through_mic = true;
  bool muted = false;
  bool retained_mic = false;
};
}
