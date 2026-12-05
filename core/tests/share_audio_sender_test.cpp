#include "share_audio.h"
#include <cassert>
#include <iostream>
#include <thread>
#include <future>
using namespace zc::detail;
using namespace ZOOM_SDK_NAMESPACE;
struct Sender : IZoomSDKShareAudioSender {
  SDKError result=SDKERR_SUCCESS;
  int calls=0; bool block=false;
  std::promise<void> entered, release;
  SDKError sendShareAudio(char* data,unsigned len,int rate,ZoomSDKAudioChannel channel) override {
    assert(len==1920 && rate==48000 && channel==ZoomSDKAudioChannel_Stereo);
    assert(reinterpret_cast<int16_t*>(data)[0]==123);
    ++calls;
    if (block) { entered.set_value(); release.get_future().wait(); }
    return result;
  }
};
int main() {
  Sender sender; int renders=0; bool selected=true;
  ShareAudio source([&](zc::ShareAudioBlock& b) { ++renders; b[0]=123; return selected; },[](std::string){});
  auto now=ShareAudio::Clock::now(); source.tick(now); assert(renders==0);
  source.prepare(); source.tick(now); assert(renders==0);
  source.onStartSendAudio(&sender); now=ShareAudio::Clock::now();
  source.tick(now); assert(sender.calls==1);
  source.tick(now); assert(sender.calls==1); // paced
  selected=false; source.tick(now+std::chrono::milliseconds(11)); assert(sender.calls==1);
  selected=true; source.tick(now+std::chrono::milliseconds(21)); assert(sender.calls==2);
  source.onStopSendAudio(); source.tick(now+std::chrono::milliseconds(40)); assert(sender.calls==2);
  source.onStartSendAudio(&sender); sender.block=true;
  auto send=std::async(std::launch::async,[&] { source.tick(ShareAudio::Clock::now()+std::chrono::milliseconds(1)); });
  sender.entered.get_future().wait();
  auto stop=std::async(std::launch::async,[&] { source.stop(); });
  assert(stop.wait_for(std::chrono::milliseconds(20))==std::future_status::timeout);
  sender.release.set_value(); send.get(); stop.get();
  source.onStartSendAudio(&sender); assert(!source.sending()); // late callback rejected
  sender.block=false; sender.result=SDKERR_INVALID_PARAMETER; source.prepare(); source.onStartSendAudio(&sender);
  now=ShareAudio::Clock::now();
  for (int i=0;i<60;++i) source.tick(now+std::chrono::milliseconds(10*i));
  assert(source.error()=="Sound isn't reaching the meeting (SDKError=3)" && !source.sending());
  sender.result=SDKERR_SUCCESS;
  for (int i=60;i<70;++i) source.tick(now+std::chrono::milliseconds(10*i));
  assert(source.error().empty() && source.sending());
  std::cout<<"share audio ABI, pacing, empty selection, stop drains, late start passed\n";
}
