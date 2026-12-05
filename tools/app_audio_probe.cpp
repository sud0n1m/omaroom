// Isolated PipeWire verification. No SDK, portal, or playback stream is opened.
#include "app_audio_tap.h"
#include <chrono>
#include <iostream>
#include <thread>
#include <cmath>
int main(int argc,char** argv) {
  if (argc!=2) { std::cerr<<"usage: zc-app-audio-probe EXACT_APP_NAME\n"; return 2; }
  zc::detail::AppAudioTap tap;
  if (!tap.start(argv[1])) { std::cerr<<tap.error()<<'\n'; return 1; }
  using Clock=std::chrono::steady_clock;
  const auto start=Clock::now(); auto next=start;
  unsigned blocks=0, arrivals=0, gone=0; bool present=false; std::string identity;
  double left=0,right=0,cross=0;
  while (Clock::now()-start<std::chrono::seconds(6)) {
    const auto apps=tap.apps(); std::vector<std::string> keys;
    for (const auto& app:apps) if (app.name==argv[1]) { keys.push_back(app.key); identity=app.key; }
    if (!keys.empty() && !present) ++arrivals;
    if (keys.empty() && present) ++gone;
    present=!keys.empty();
    if (!keys.empty()) tap.select(keys);
    const auto block=tap.read();
    for (size_t i=0;i<block.size();i+=2) {
      left+=double(block[i])*block[i]; right+=double(block[i+1])*block[i+1]; cross+=double(block[i])*block[i+1];
    }
    if (tap.state().left>0) ++blocks;
    next+=std::chrono::milliseconds(10); std::this_thread::sleep_until(next);
  }
  tap.stop();
  std::cout<<"identity="<<identity<<" audible_blocks="<<blocks<<" arrivals="<<arrivals<<" departures="<<gone
    <<" left_energy="<<left<<" right_energy="<<right<<" correlation="<<(left*right>0?cross/std::sqrt(left*right):0)<<'\n';
  return blocks>100 && left>0 && right>0?0:1;
}
