#include "zc/audio_source.h"
#include "audio_level.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <numbers>
#include <algorithm>
int main() {
  auto source=zc::make_mic_tone(); zc::AudioBlock pcm; zc::detail::AudioRms meter;
  unsigned windows=0;
  for (uint64_t first=0;first<48000*4;first+=pcm.size()) {
    source->render(first,pcm);
    meter.pcm16(reinterpret_cast<const char*>(pcm.data()),sizeof(pcm),48000,1,[&](float) {
      const auto r=meter.reading();
      const bool tone=(windows/10)%2==0;
      if ((tone && (std::abs(r.rms_db+20)>0.01 || std::abs(r.peak_db+16.99)>0.02)) ||
          (!tone && r.rms_db!=-120)) throw std::runtime_error("tone PCM calibration/cadence mismatch");
      ++windows;
    });
  }
  if (windows!=40) return 1;
  for (auto [hz,db]:{std::pair{0.0,-20.0},{24000.0,-20.0},{440.0,0.0},
                    {440.0,-91.0},{std::numeric_limits<double>::quiet_NaN(),-20.0}}) {
    try { zc::make_mic_tone(hz,db); return 2; } catch (const std::invalid_argument&) {}
  }
  // The speech-band source is normalized over a full active second; its
  // 100 ms envelopes vary, unlike the explicit calibration sine.
  auto speech=zc::make_mic_speech();
  double squares=0; int peak=0; std::vector<double> wave;
  for (uint64_t first=0;first<48000*2;first+=pcm.size()) {
    speech->render(first,pcm);
    for (const auto sample:pcm) {
      if (first>=48000 && sample!=0) throw std::runtime_error("speech silence is not digital zero");
      if (first<48000) { squares+=double(sample)*sample; peak=std::max(peak,std::abs(int(sample))); wave.push_back(sample); }
    }
  }
  const double rms=std::sqrt(squares/48000);
  if (std::abs(20*std::log10(rms/32768)+20)>.002 || peak>=32767)
    throw std::runtime_error("speech RMS/peak calibration mismatch");
  // Integer-bin DFT checks speech-band carriers and rejects DC/out-of-band.
  auto power=[&](int hz) {
    double re=0,im=0;
    for (size_t n=0;n<wave.size();++n) {
      const double phase=2*std::numbers::pi*hz*n/48000;
      re+=wave[n]*std::cos(phase); im+=wave[n]*std::sin(phase);
    }
    return re*re+im*im;
  };
  for (int hz:{0,100,200,3500,6000})
    if (power(hz)>power(400)*1e-6) throw std::runtime_error("unexpected out-of-band speech energy");
  speech->render(96000,pcm);
  for (size_t n=0;n<pcm.size();++n) if (pcm[n]!=wave[n]) throw std::runtime_error("speech phase repetition mismatch");
  try { zc::make_mic_speech(0); return 3; } catch (const std::invalid_argument&) {}
  std::cout << "Speech PCM RMS=" << rms << " peak=" << peak << "; ";
  std::cout << "40 measured tone/silence windows calibrated; invalid settings rejected\n";
}
