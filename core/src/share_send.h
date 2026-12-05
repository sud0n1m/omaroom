#pragma once
#include <cstdint>
#include <string>

namespace zc::detail {
// Used under the sender mutex. Latches before posting cleanup to the worker,
// preventing additional sends while capture/pump teardown is queued.
class ShareSendFailure {
 public:
  bool stopped() const { return stopped_; }
  template<class Stop> void observe(int result, const std::string& name,
                                    uint32_t width, uint32_t height, Stop stop) {
    if (stopped_) return;
    if (!result) { consecutive_ = 0; return; }
    if (++consecutive_ < 3) return;
    stopped_ = true;
    stop("Screen share stopped: " + std::to_string(width) + "x" + std::to_string(height) +
         " sendShareFrame SDKError=" + std::to_string(result) + " (" + name + ") after 3 consecutive errors");
  }
 private:
  unsigned consecutive_ = 0;
  bool stopped_ = false;
};
}
