#pragma once
#include "zc/share_audio.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <span>
namespace zc::detail {
inline int16_t clip_share_sample(float value) {
  return static_cast<int16_t>(std::clamp(std::round(value),-32768.f,32767.f));
}
inline float share_meter(double energy,size_t samples) {
  const double rms=samples?std::sqrt(energy/samples)/32768.:0;
  return rms>0?std::clamp(float((20*std::log10(rms)+60)/60),0.f,1.f):0;
}
class ShareMixer {
 public:
  void add(const ShareAudioBlock& block) { for (size_t i=0;i<block.size();++i) sum_[i]+=block[i]; }
  ShareAudioBlock finish(float db) const {
    ShareAudioBlock block; const float gain=std::pow(10.f,db/20.f);
    for (size_t i=0;i<block.size();++i) block[i]=clip_share_sample(sum_[i]*gain);
    return block;
  }
 private:
  std::array<float,960> sum_{};
};
// Bounded stereo ring. Overflow drops old frames; drift correction removes or
// repeats one complete stereo frame at the 20/40 ms watermarks. Empty = silence.
class ShareRing {
 public:
  void clear() { frames_.clear(); last_={}; }
  size_t size() const { return frames_.size(); }
  void push(std::span<const int16_t> pcm) {
    for (size_t i=0;i+1<pcm.size();i+=2) frames_.push_back({pcm[i],pcm[i+1]});
    while (frames_.size()>2880) frames_.pop_front();
  }
  ShareAudioBlock read() {
    ShareAudioBlock block{};
    if (frames_.size()>1920) frames_.pop_front();
    const bool repeat=!frames_.empty() && frames_.size()<960;
    for (size_t f=0;f<480;++f) {
      std::array<int16_t,2> sample{};
      if (repeat && f==0) sample=last_;
      else if (!frames_.empty()) { sample=frames_.front(); frames_.pop_front(); last_=sample; }
      block[2*f]=sample[0]; block[2*f+1]=sample[1];
    }
    return block;
  }
 private:
  std::deque<std::array<int16_t,2>> frames_;
  std::array<int16_t,2> last_{};
};
}
