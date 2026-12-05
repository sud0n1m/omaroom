#pragma once
// Self-tile preview that does not need the host's raw-recording privilege.
//
// For a non-host, IZoomSDKRenderer on our own user ID fails with
// SDKERR_NO_PERMISSION exactly like remote video (2026-10-13 log:
// "Raw createRenderer userID=<self> SDKError=12"), so the self tile showed only
// the letter avatar while the camera was being sent. The SDK's camera
// pre-processor (IZoomSDKVideoSourceHelper::setPreProcessor) sees every frame
// the SDK captured from the selected camera before encoding. Reading it does not
// open the camera a second time, so there is no V4L2 contention.
//
// The tap never modifies the SDK's buffers. Callbacks run on an SDK capture
// thread; enable/disable run on the client worker. disable() returns only after
// any in-flight callback has finished, so the sink can be torn down afterwards.
#include "zc/frame.h"
#include "zoom_sdk_raw_data_def.h"
#include "rawdata/rawdata_video_source_helper_interface.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>

namespace zc::detail {

// Builds a Frame view over a pre-processor buffer. Returns false for frames the
// renderer cannot draw (null planes, odd or zero size, strides narrower than a row).
bool preprocess_frame(YUVProcessDataI420& data, int64_t timestamp_us, Frame& out);

class SelfPreviewTap final : public ZOOM_SDK_NAMESPACE::IZoomSDKPreProcessor {
 public:
  using Deliver = std::function<void(UserId, const Frame&)>;
  // Called (from the capture thread) when the delivered size changes.
  using SizeNote = std::function<void(UserId, uint32_t width, uint32_t height)>;
  SelfPreviewTap(Deliver deliver, SizeNote note);

  void enable(UserId user);   // starts forwarding frames as `user`'s video
  void disable();             // stops forwarding; waits for an in-flight callback
  UserId user() const { return user_.load(); }
  uint64_t delivered() const { return delivered_.load(); }

  void onPreProcessRawData(YUVProcessDataI420* data) override;

 private:
  std::mutex mutex_;  // held for the whole callback; disable() takes it to drain
  Deliver deliver_;
  SizeNote note_;
  std::atomic<UserId> user_{0};
  std::atomic<uint64_t> delivered_{0};
  uint64_t last_size_ = 0;  // guarded by mutex_
};

}  // namespace zc::detail
