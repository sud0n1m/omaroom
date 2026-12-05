#pragma once
#include <QtGlobal>
#include <algorithm>

// Receive-budget priority follows the active speaker with hysteresis. Each
// change of priority re-ranks the budget: two SDK resolution changes, each a
// keyframe request and decoder restart, plus visible softening. A new speaker
// must hold the floor for holdMs; brief interjections change nothing; the
// priority speaker keeps it until the next sustained speaker. The first
// speaker takes priority at once (nothing to downgrade). Time is injected.
struct SpeakerPriority {
  static constexpr qint64 holdMs = 2500;
  uint priority = 0;
  // Active speaker changed. Returns ms until promote() should run, or -1.
  qint64 speaking(uint id, uint self, qint64 nowMs) {
    if (!id || id == self || id == priority) { candidate_ = 0; return -1; }
    if (!priority) { priority = id; candidate_ = 0; return -1; }
    if (candidate_ != id) { candidate_ = id; since_ = nowMs; }
    return std::max<qint64>(0, since_ + holdMs - nowMs);
  }
  // True when the candidate held the floor long enough and became priority.
  bool promote(qint64 nowMs) {
    if (!candidate_ || nowMs - since_ < holdMs) return false;
    priority = candidate_; candidate_ = 0;
    return true;
  }
  void reset() { priority = candidate_ = 0; }
 private:
  uint candidate_ = 0;
  qint64 since_ = 0;
};
