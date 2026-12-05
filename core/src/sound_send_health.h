#pragma once
#include <string>
namespace zc::detail {
// Fail immediately rather than advertising transport permission as delivery.
// Recovery needs 10 consecutive successful 10 ms blocks, avoiding green flashes.
class SoundSendHealth {
 public:
  void reset() { *this={}; }
  void record(int result) {
    if (result) { failure_=result; successes_=0; }
    else if (++successes_>=10) failure_=0;
    attempted_=true;
  }
  bool healthy() const { return attempted_ && !failure_; }
  std::string error() const {
    return failure_ ? "Sound isn't reaching the meeting (SDKError="+std::to_string(failure_)+")" : "";
  }
 private:
  int failure_=0;
  unsigned successes_=0;
  bool attempted_=false;
};
}
