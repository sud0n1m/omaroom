#include "zc/audio_source.h"
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <algorithm>
#include <vector>
namespace zc {
namespace {
class Tone final : public AudioSource {
 public:
  Tone(double hz,double db):hz_(hz), amplitude_(32768*std::sqrt(2.0)*std::pow(10.0,db/20)) {}
  void render(uint64_t first,AudioBlock& pcm) override {
    for (size_t i=0;i<pcm.size();++i) {
      const auto sample=first+i;
      pcm[i]=(sample/48000)%2 ? 0 : static_cast<int16_t>(std::lround(amplitude_*std::sin(
        2*std::numbers::pi*std::fmod(static_cast<double>(sample)*hz_/48000,1.0))));
    }
  }
 private:
  double hz_,amplitude_;
};
class SpeechBurst final : public AudioSource {
 public:
  explicit SpeechBurst(double db) {
    if (!std::isfinite(db) || db < -90 || db > 0) throw std::invalid_argument("Invalid speech-burst dBFS");
    std::vector<double> waveform(48000);
    double squares=0,peak=0;
    for (size_t n=0;n<waveform.size();++n) {
      const double t=static_cast<double>(n)/48000;
      double value=0;
      // 18 carriers, 400..3290 Hz. 4/7 Hz modulation gives syllabic dynamics;
      // all active-second frequency components remain inside 300..3400 Hz.
      for (int k=0;k<18;++k) {
        const double phase=std::numbers::pi*k*(k-1)/18;
        value+=std::sin(2*std::numbers::pi*(400+170*k)*t+phase);
      }
      value*=0.65+0.25*std::sin(2*std::numbers::pi*4*t)+0.1*std::sin(2*std::numbers::pi*7*t);
      waveform[n]=value; squares+=value*value; peak=std::max(peak,std::abs(value));
    }
    const double gain=32768*std::pow(10.0,db/20)/std::sqrt(squares/waveform.size());
    if (peak*gain>32767) throw std::invalid_argument("Requested speech-burst RMS would clip PCM16");
    for (size_t n=0;n<waveform.size();++n) pcm_[n]=static_cast<int16_t>(std::lround(waveform[n]*gain));
  }
  void render(uint64_t first,AudioBlock& pcm) override {
    for (size_t n=0;n<pcm.size();++n) {
      const auto sample=first+n;
      pcm[n]=(sample/48000)%2?0:pcm_[sample%48000];
    }
  }
 private:
  std::array<int16_t,48000> pcm_{};
};

}
std::shared_ptr<AudioSource> make_mic_tone(double hz,double dbfs) {
  if (!std::isfinite(hz) || hz<=0 || hz>=24000 || !std::isfinite(dbfs) || dbfs < -90 || dbfs > -3.011)
    throw std::invalid_argument("virtual mic tone requires 0 < Hz < 24000 and -90 <= dBFS <= -3.011 (unclipped RMS)");
  return std::make_shared<Tone>(hz,dbfs);
}
std::shared_ptr<AudioSource> make_mic_speech(double dbfs) {
  return std::make_shared<SpeechBurst>(dbfs);
}
}
