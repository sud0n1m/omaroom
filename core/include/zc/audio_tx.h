#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>

namespace zc {
enum class AudioJoin { Unknown, None, Voip, Phone };
inline const char* audio_join_name(AudioJoin v) {
  switch (v) { case AudioJoin::None: return "NONE"; case AudioJoin::Voip: return "VOIP";
    case AudioJoin::Phone: return "PHONE"; default: return "UNKNOWN"; }
}
enum class AudioTxVerdict { Idle, Sending, NotReaching, NoAudio, MuteMismatch };
inline const char* audio_tx_name(AudioTxVerdict v) {
  switch (v) { case AudioTxVerdict::Sending:return "Sending"; case AudioTxVerdict::NotReaching:return "NotReaching";
    case AudioTxVerdict::NoAudio:return "NoAudio"; case AudioTxVerdict::MuteMismatch:return "MuteMismatch";
    default:return "Idle"; }
}
struct AudioTxSample {
  float local_dbfs=-120;
  int sdk_level=-1; // -1 means unavailable, never evidence of silence.
  bool sdk_muted=true;
  AudioJoin join=AudioJoin::Unknown;
  bool mute_intent=true;
  AudioTxVerdict verdict=AudioTxVerdict::Idle;
};
// Explicit monotonic milliseconds make this independent of SDK, Qt and wall time.
// Samples describe the preceding interval (max 250ms); gaps cannot manufacture speech.
class AudioTxMonitor {
  struct Interval { int64_t start, end; };
  std::deque<Interval> speech_;
  int64_t entered_=-1, previous_=-1, mismatch_=-1, lastSending_=-1;
 public:
  void reset() { *this=AudioTxMonitor{}; }
  AudioTxVerdict update(int64_t now, bool in_meeting, const AudioTxSample& s) {
    const auto verdict=rawUpdate(now,in_meeting,s);
    if (verdict==AudioTxVerdict::Sending) lastSending_=now;
    // Keep speech/silence flicker out of the UI. Explicit mute/disconnect and
    // warnings take effect immediately; only Sending -> Idle is delayed.
    if (verdict==AudioTxVerdict::Idle && in_meeting && !s.sdk_muted && !s.mute_intent &&
        s.join==AudioJoin::Voip && lastSending_>=0 && now-lastSending_<2000)
      return AudioTxVerdict::Sending;
    if (verdict!=AudioTxVerdict::Idle && verdict!=AudioTxVerdict::Sending) lastSending_=-1;
    if (s.sdk_muted || s.mute_intent || s.join!=AudioJoin::Voip) lastSending_=-1;
    return verdict;
  }
 private:
  AudioTxVerdict rawUpdate(int64_t now, bool in_meeting, const AudioTxSample& s) {
    if (!in_meeting || (previous_>=0 && now<previous_)) { reset(); return AudioTxVerdict::Idle; }
    if (entered_<0) entered_=now;
    const auto dt=previous_<0?0:std::clamp<int64_t>(now-previous_,0,250);
    previous_=now;
    if (s.sdk_muted!=s.mute_intent) { if (mismatch_<0) mismatch_=now; }
    else mismatch_=-1;
    const bool voice=std::isfinite(s.local_dbfs) && s.local_dbfs>=-40;
    const bool eligible=!s.sdk_muted && !s.mute_intent && s.join==AudioJoin::Voip && s.sdk_level==0;
    if (!eligible) speech_.clear();
    else if (voice && dt) speech_.push_back({now-dt,now});
    while (!speech_.empty() && speech_.front().end<=now-5000) speech_.pop_front();
    if (mismatch_>=0 && now-mismatch_>1000) return AudioTxVerdict::MuteMismatch;
    if ((s.join==AudioJoin::None || s.join==AudioJoin::Unknown) && now-entered_>5000) return AudioTxVerdict::NoAudio;
    if (s.sdk_muted || s.mute_intent || !voice) return AudioTxVerdict::Idle;
    if (s.join==AudioJoin::Voip && s.sdk_level>0) return AudioTxVerdict::Sending;
    int64_t duration=0;
    for (auto i:speech_) duration+=i.end-std::max(i.start,now-5000);
    return eligible && duration>=1500?AudioTxVerdict::NotReaching:AudioTxVerdict::Idle;
  }
};
}
