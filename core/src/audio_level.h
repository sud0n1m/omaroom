#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>

namespace zc::detail {
struct MeterScale {
  float floor=-50, ceiling=-6;
  static MeterScale environment() {
    MeterScale result;
    auto read=[](const char* name,float fallback) {
      const char* text=std::getenv(name); if (!text) return fallback;
      char* end=nullptr; const float value=std::strtof(text,&end);
      return end!=text && *end=='\0' && std::isfinite(value)?value:fallback;
    };
    result.floor=read("ZC_METER_FLOOR_DBFS",-50);
    result.ceiling=read("ZC_METER_FULL_DBFS",-6);
    if (result.floor>=result.ceiling || result.ceiling>0 || result.floor < -120) return {};
    return result;
  }
  float map(float db) const { return std::clamp((db-floor)/(ceiling-floor),0.0f,1.0f); }
};
inline float dbfs(float amplitude) { return amplitude>0?20*std::log10(amplitude):-120.0f; }
struct AudioReading {
  float rms_db=-120, peak_db=-120, held_peak_db=-120;
  float rms_level=0, peak_level=0;
};
// Streaming 100 ms RMS/peak windows; channel-interleaved samples count equally.
class AudioRms {
 public:
  AudioReading reading() const { return reading_; }
  template<class Publish>
  void pcm16(const char* bytes, size_t size, unsigned rate, unsigned channels, Publish publish) {
    if (!bytes || !configure(rate,channels)) return;
    for (size_t i=0;i+sizeof(int16_t)<=size;i+=sizeof(int16_t)) {
      int16_t sample; std::memcpy(&sample,bytes+i,sizeof(sample));
      add(static_cast<float>(sample)/32768.0f,publish);
    }
  }
  template<class Publish>
  void floats(const float* samples, size_t count, unsigned rate, unsigned channels, Publish publish) {
    if (!samples || !configure(rate,channels)) return;
    for (size_t i=0;i<count;++i) add(samples[i],publish);
  }
 private:
  size_t window_=0, count_=0; double sum_=0;
  float peak_=0, held_=0;
  unsigned hold_=0;
  MeterScale scale_=MeterScale::environment();
  AudioReading reading_;
  unsigned rate_=0, channels_=0;
  bool configure(unsigned rate,unsigned channels) {
    if (rate<10 || rate>384000 || !channels || channels>64) return false;
    if (rate_!=rate || channels_!=channels) {
      rate_=rate; channels_=channels; window_=static_cast<size_t>(rate)*channels/10; count_=0; sum_=0; peak_=held_=0; hold_=0; reading_={};
    }
    return true;
  }
  template<class Publish> void add(float sample,Publish publish) {
    if (!std::isfinite(sample)) sample=0;
    sample=std::clamp(sample,-1.0f,1.0f);
    sum_+=static_cast<double>(sample)*sample;
    peak_=std::max(peak_,std::abs(sample));
    if (++count_==window_) {
      const float rms=static_cast<float>(std::sqrt(sum_/count_));
      if (peak_>=held_) { held_=peak_; hold_=3; }
      else if (hold_>0) --hold_;
      else held_=peak_;
      reading_={dbfs(rms),dbfs(peak_),dbfs(held_),scale_.map(dbfs(rms)),scale_.map(dbfs(held_))};
      publish(rms);
      sum_=0; count_=0; peak_=0;
    }
  }
};
}
