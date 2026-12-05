#pragma once
#include "zc/audio_source.h"
#include "zc/share_audio.h"
#include "share_audio_mix.h"
#include <deque>
#include <span>
namespace zc::detail {
class MonoRing {
 public:
  void clear() { samples_.clear(); last_=0; }
  void push(std::span<const int16_t> samples) {
    for (auto s:samples) samples_.push_back(s);
    while (samples_.size()>2880) samples_.pop_front();
  }
  AudioBlock read() {
    AudioBlock block{};
    if (samples_.size()>1920) samples_.pop_front();
    const bool repeat=!samples_.empty() && samples_.size()<960;
    for (size_t i=0;i<block.size();++i) {
      if (repeat && i==0) block[i]=last_;
      else if (!samples_.empty()) { block[i]=last_=samples_.front(); samples_.pop_front(); }
    }
    return block;
  }
 private:
  std::deque<int16_t> samples_;
  int16_t last_=0;
};
inline AudioBlock mix_microphone_apps(const AudioBlock& mic,const ShareAudioBlock& apps) {
  AudioBlock out;
  for (size_t i=0;i<out.size();++i)
    out[i]=clip_share_sample(float(mic[i])+(float(apps[2*i])+float(apps[2*i+1]))*.5f);
  return out;
}
}
