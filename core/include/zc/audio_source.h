#pragma once
#include <array>
#include <cstdint>
#include <memory>
namespace zc {
// Fixed 10 ms blocks: 48 kHz mono signed PCM16. Called serially by the client;
// source lifetime is shared, and no calls occur outside the sending lifecycle.
using AudioBlock = std::array<int16_t,480>;
class AudioSource {
 public:
  virtual ~AudioSource() = default;
  virtual void render(uint64_t first_sample, AudioBlock& pcm) = 0;
};
// One second tone / one second digital silence; dBFS is RMS, not peak.
// Throws for nonfinite, nonpositive/Nyquist frequency or RMS outside [-90,-3.011].
// Diagnostic sine retained for explicit frequency/amplitude calibration.
std::shared_ptr<AudioSource> make_mic_tone(double hz=440, double dbfs=-20);
// Default e2e signal: amplitude-modulated speech-band multitone, normalized
// over the active second to dbfs RMS, then one second digital silence.
// Throws for nonfinite/too-low amplitude or a requested RMS that would clip.
std::shared_ptr<AudioSource> make_mic_speech(double dbfs=-20);
}
