#pragma once
#include "audio_level.h"
#include "zc/frame.h"
#include <chrono>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace zc::detail {
// SDK-independent, thread-safe bridge from raw callbacks to the 10 Hz owner tick.
class SpeakingLevels {
 public:
  using Clock=std::chrono::steady_clock;
  using Time=Clock::time_point;
  void use_raw(bool enabled) { std::lock_guard lock(mutex_); raw_available_=enabled; }
  // Measured dBFS only. No activity fallback and no inverse of the clipped UI scale.
  std::map<UserId,AudioReading> readings(Time now=Clock::now()) {
    std::lock_guard lock(mutex_);
    std::map<UserId,AudioReading> result;
    for (const auto& [id,row]:raw_)
      if (row.updated!=Time{} && now-row.updated<=std::chrono::milliseconds(300))
        result[id]=row.rms.reading();
    return result;
  }
  void active(const std::vector<UserId>& ids) {
    std::lock_guard lock(mutex_); active_={ids.begin(),ids.end()};
  }
  void pcm(UserId id,const char* bytes,size_t size,unsigned rate,unsigned channels,Time now=Clock::now()) {
    std::lock_guard lock(mutex_);
    auto& row=raw_[id]; row.received=now;
    row.rms.pcm16(bytes,size,rate,channels,[&](float) { row.level=row.rms.reading().rms_level; row.peak=row.rms.reading().peak_level; row.updated=now; });
  }
  std::map<UserId,std::pair<float,float>> sample_levels(Time now=Clock::now()) {
    std::lock_guard lock(mutex_);
    std::map<UserId,std::pair<float,float>> result;
    for (auto id:previous_) result[id]={0,0};
    for (auto id:active_) result[id]=raw_available_?std::pair{0.0f,0.0f}:std::pair{0.6f,0.6f};
    for (auto it=raw_.begin();it!=raw_.end();) {
      auto& row=it->second;
      if (row.updated!=Time{} && now-row.updated<=std::chrono::milliseconds(300)) {
        result[it->first]={row.level,row.peak}; ++it;
      } else if (now-row.received>std::chrono::milliseconds(300)) it=raw_.erase(it);
      else ++it;
    }
    previous_.clear();
    for (const auto& [id,level]:result) if (level.first>0 || level.second>0) previous_.insert(id);
    return result;
  }
  std::map<UserId,float> sample(Time now=Clock::now()) {
    std::map<UserId,float> result;
    for (const auto& [id,level]:sample_levels(now)) result[id]=level.first;
    return result;
  }
  void clear_raw() { std::lock_guard lock(mutex_); raw_.clear(); }
  void clear() { std::lock_guard lock(mutex_); raw_.clear(); active_.clear(); }
 private:
  struct Row { AudioRms rms; float level=0, peak=0; Time updated{}, received{}; };
  bool raw_available_=false;
  std::mutex mutex_;
  std::map<UserId,Row> raw_;
  std::set<UserId> active_, previous_;
};
}
