#pragma once
#include "cadence.h"
#include <cmath>

namespace omaroom {
// Sender clock -> local monotonic milliseconds. Fixed six-second observation
// window (up to 360 samples). No timestamp origin is assumed or logged.
class PlayoutClock {
  struct Sample { double time=0, offset=0; };
  std::array<Sample,360> samples_{};
  size_t next_=0, count_=0;
  uint64_t previous_=0, origin_=0;
  double previousArrival_=0, originArrival_=0, offset_=0;
  unsigned good_=0;
 public:
  Cadence timestamps, jitter, rawDeltas;
  double rawElapsed=0, localElapsed=0;
  uint64_t invalid=0;
  double cadence=1000.0/30, target=0, rate=0;
  bool valid=false;
  double sender=0;
  void observe(uint64_t stamp, double arrival) {
    // Keep unscaled evidence even when the documented unit is wrong and the
    // discontinuity guard rejects every timestamp for presentation.
    if (stamp && previous_ && stamp>previous_ && arrival>previousArrival_) {
      const double delta=static_cast<double>(stamp-previous_);
      rawDeltas.add(delta); rawElapsed+=delta; localElapsed+=arrival-previousArrival_;
    }
    const bool reset=!stamp || (previous_ && (stamp<=previous_ || stamp-previous_>10000)) ||
      (previousArrival_ && arrival-previousArrival_>10000) ||
      (previous_ && stamp>previous_ && static_cast<double>(stamp-previous_)-(arrival-previousArrival_)>250);
    if (reset) {
      ++invalid; count_=next_=good_=0; valid=false; target=rate=0; origin_=0;
    }
    if (!stamp) { previous_=0; previousArrival_=arrival; return; }
    if (!origin_) { origin_=stamp; originArrival_=arrival; }
    sender=static_cast<double>(stamp-origin_);
    if (previous_ && !reset) {
      const double delta=static_cast<double>(stamp-previous_);
      timestamps.add(delta);
      cadence+=0.05*(std::clamp(delta, 8.0, 1000.0)-cadence);
      ++good_;
    }
    const double difference=arrival-sender;
    samples_[next_]={arrival,difference}; next_=(next_+1)%samples_.size();
    count_=std::min(count_+1,samples_.size());
    double minimum=difference;
    for (size_t i=0;i<count_;++i)
      if (arrival-samples_[i].time<=6000) minimum=std::min(minimum,samples_[i].offset);
    if (count_==1) offset_=minimum;
    else offset_+=std::clamp(minimum-offset_,-1.0,0.1); // drift, not packet jitter
    std::array<double,360> residuals{}; size_t n=0;
    for (size_t i=0;i<count_;++i)
      if (arrival-samples_[i].time<=6000) residuals[n++]=std::max(0.0,samples_[i].offset-minimum);
    std::sort(residuals.begin(),residuals.begin()+n);
    target=std::clamp(residuals[static_cast<size_t>(double(n-1)*.95)],0.0,100.0);
    jitter.add(std::max(0.0,difference-minimum));
    if (sender>=1000 && arrival>originArrival_) rate=sender/(arrival-originArrival_);
    valid=good_>=3;
    previous_=stamp; previousArrival_=arrival;
  }
  double due() const { return sender+offset_+target; }
  void clearStats() { timestamps.clear(); jitter.clear(); rawDeltas.clear(); rawElapsed=localElapsed=0; invalid=0; }
};
}
