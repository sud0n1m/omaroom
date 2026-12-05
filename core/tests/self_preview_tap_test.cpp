#include "self_preview_tap.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
using namespace std::chrono_literals;
namespace {
void require(bool ok,const char* what) { if (!ok) { std::fprintf(stderr,"FAIL: %s\n",what); std::exit(1); } }
// Padded planes, as a camera pipeline commonly hands them out.
struct Data final : YUVProcessDataI420 {
  unsigned w=640,h=360,ys=704,cs=352,vs=352,rotation=90;
  std::vector<char> y=std::vector<char>(704*360,'y'),u=std::vector<char>(352*180,'u'),v=std::vector<char>(352*180,'v');
  bool null_plane=false;
  unsigned GetWidth() override { return w; }
  unsigned GetHeight() override { return h; }
  char* GetYBuffer(unsigned) override { return null_plane?nullptr:y.data(); }
  char* GetUBuffer(unsigned) override { return u.data(); }
  char* GetVBuffer(unsigned) override { return v.data(); }
  unsigned GetYStride() override { return ys; }
  unsigned GetUStride() override { return cs; }
  unsigned GetVStride() override { return vs; }
  unsigned GetRotation() override { return rotation; }
  bool IsLimitedI420() override { return true; }
};
}
int main() {
  std::atomic<unsigned> frames{0}, notes{0};
  zc::UserId seen=0; zc::Frame last;
  std::atomic<bool> slow{false}, inside{false};
  zc::detail::SelfPreviewTap tap(
    [&](zc::UserId user,const zc::Frame& f) {
      inside=true; if (slow) std::this_thread::sleep_for(100ms);
      seen=user; last=f; ++frames; inside=false;
    },
    [&](zc::UserId,uint32_t,uint32_t) { ++notes; });
  Data data;

  // Not enabled: the SDK keeps sending, the tap forwards nothing.
  tap.onPreProcessRawData(&data); tap.onPreProcessRawData(nullptr);
  require(frames==0,"disabled tap forwards nothing");

  tap.enable(16788480);
  tap.onPreProcessRawData(&data);
  require(frames==1 && seen==16788480,"enabled tap forwards as self user");
  require(last.width==640 && last.height==360,"size preserved");
  require(last.y_stride==704 && last.uv_stride==352,"padded strides preserved, not repacked");
  require(last.y==reinterpret_cast<const uint8_t*>(data.y.data()),"zero-copy view of SDK planes");
  require(last.rotation==90 && last.timestamp_us>0,"rotation and local timestamp");
  tap.onPreProcessRawData(&data);
  require(frames==2 && notes==1,"size note only on change");
  data.w=1280; data.h=720; data.ys=1280; data.cs=data.vs=640;
  data.y.resize(1280*720); data.u.resize(640*360); data.v.resize(640*360);
  tap.onPreProcessRawData(&data);
  require(frames==3 && notes==2,"size change noted");

  // Frames the renderer cannot draw are dropped.
  data.w=641; tap.onPreProcessRawData(&data); data.w=1280;
  data.ys=1000; tap.onPreProcessRawData(&data); data.ys=1280;
  data.vs=600; tap.onPreProcessRawData(&data); data.vs=640;
  data.null_plane=true; tap.onPreProcessRawData(&data); data.null_plane=false;
  require(frames==3,"invalid frames rejected");
  require(tap.delivered()==3,"delivered count");

  // disable() waits for a callback already inside the sink.
  slow=true;
  std::thread capture([&] { tap.onPreProcessRawData(&data); });
  while (!inside) std::this_thread::yield();
  tap.disable();
  require(!inside && frames==4,"disable drains in-flight callback");
  capture.join();
  slow=false;
  tap.onPreProcessRawData(&data);
  require(frames==4 && tap.user()==0,"no frames after disable");

  // Re-enable resets the size note.
  tap.enable(7); tap.onPreProcessRawData(&data);
  require(frames==5 && seen==7 && notes==3,"re-enable");
  std::puts("self preview tap ok");
}
