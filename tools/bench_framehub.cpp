// CPU copy/ownership benchmark. No UI, SDK initialization, or meeting.
#include "framehub.h"
#include <chrono>
#include <cstdio>
#include <vector>

int main() {
  constexpr uint32_t w=1920,h=1080;
  std::vector<uint8_t> bytes(size_t(w)*h*3/2,128);
  const zc::Frame input{w,h,bytes.data(),bytes.data()+w*h,bytes.data()+w*h*5/4,w,w/2,0,0};
  FrameHub hub;
  VideoFrame held;
  std::vector<const char*> addresses;
  for (int i=0;i<9;++i) {
    if (!hub.push(2,zc::StreamKind::Video,input) || !hub.latest(2,zc::StreamKind::Video,0,&held)) return 1;
    addresses.push_back(held.y.constData());
  }
  // With only the latest frame held by a consumer, all three allocations reuse.
  for (size_t i=3;i<addresses.size();++i) if(addresses[i]!=addresses[i%3]) return 2;
  const auto start=std::chrono::steady_clock::now();
  for (int i=0;i<1000;++i) {
    if (!hub.push(2,zc::StreamKind::Video,input) || !hub.latest(2,zc::StreamKind::Video,0,&held)) return 3;
  }
  const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/1000;
  // A delayed consumer's bytes must remain valid when producer wraps its pool.
  const auto old=held;
  bytes[0]=99;
  for(int i=0;i<6;++i) {
    if (!hub.push(2,zc::StreamKind::Video,input) || !hub.latest(2,zc::StreamKind::Video,0,&held)) return 5;
  }
  if(old.y[0]!=char(128)) return 4;
  // A blocked consumer admits one frame; every subsequent callback skips copy.
  held = {};
  if (!hub.push(2,zc::StreamKind::Video,input)) return 6;
  const auto before = hub.statistics();
  for (int i=0;i<1000;++i) if (hub.push(2,zc::StreamKind::Video,input)) return 7;
  const auto after = hub.statistics();
  if (after.copiedBytes != before.copiedBytes || after.droppedUnread-before.droppedUnread != 1000) return 8;
  // All three slots can be externally retained without forcing COW detachment.
  FrameHub pinned;
  VideoFrame retained[3];
  for (auto& item : retained)
    if (!pinned.push(2,zc::StreamKind::Video,input) || !pinned.latest(2,zc::StreamKind::Video,0,&item)) return 9;
  if (pinned.push(2,zc::StreamKind::Video,input) || pinned.statistics().droppedPinned != 1) return 10;
  retained[0] = {};
  if (!pinned.push(2,zc::StreamKind::Video,input)) return 11;
  bool missing=false;
  pinned.end(2,zc::StreamKind::Video);
  if (pinned.latest(2,zc::StreamKind::Video,0,&held,&missing) || !missing) return 12;
  missing=true;
  if (!hub.latest(2,zc::StreamKind::Video,0,&held,&missing) || missing) return 13;
  if (hub.latest(2,zc::StreamKind::Video,held.sequence,&held,&missing) || missing) return 14;
  std::printf("1000 unread frames and one pinned frame dropped before copy; bytes unchanged\n");
  std::printf("1920x1080 push + shallow latest: %.4f ms/frame; 3 pooled addresses reused; delayed consumer preserved\n",ms);
}
