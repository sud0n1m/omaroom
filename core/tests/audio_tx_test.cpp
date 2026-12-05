#include "zc/audio_tx.h"
#include <cassert>
#include <limits>
using namespace zc;
int main() {
  AudioTxMonitor m;
  AudioTxSample s{-25,0,false,AudioJoin::Voip,false};
  auto tick=[&](int t) { return m.update(t,true,s); };
  for (int t=0;t<1600;t+=200) assert(tick(t)==AudioTxVerdict::Idle);
  assert(tick(1600)==AudioTxVerdict::NotReaching);
  s.sdk_level=1; assert(tick(1800)==AudioTxVerdict::Sending);
  s.sdk_level=0; assert(tick(2000)==AudioTxVerdict::Sending);
  s.local_dbfs=-80; assert(tick(2200)==AudioTxVerdict::Sending);
  assert(tick(3799)==AudioTxVerdict::Sending);
  assert(tick(3800)==AudioTxVerdict::Idle);
  m.reset(); s.local_dbfs=-40;
  // Intermittent speech accumulates; silence doesn't count or trigger a verdict.
  for(int t=0;t<=3000;t+=200) { s.local_dbfs=t%400==0?-40:-80; tick(t); }
  s.local_dbfs=-40; assert(tick(3200)==AudioTxVerdict::NotReaching);
  s.local_dbfs=-80; for(int t=3400;t<=8400;t+=200) assert(tick(t)==AudioTxVerdict::Idle);
  s.local_dbfs=-25; assert(tick(8600)==AudioTxVerdict::Idle);
  m.reset(); s.sdk_muted=true;
  assert(tick(0)==AudioTxVerdict::Idle); assert(tick(1000)==AudioTxVerdict::Idle);
  assert(tick(1001)==AudioTxVerdict::MuteMismatch);
  s.mute_intent=true; assert(tick(1200)==AudioTxVerdict::Idle);
  s.sdk_muted=false; tick(1400); assert(tick(2401)==AudioTxVerdict::MuteMismatch);
  m.reset(); s.join=AudioJoin::None; s.sdk_muted=true;
  tick(0); assert(tick(5000)==AudioTxVerdict::Idle); assert(tick(5001)==AudioTxVerdict::NoAudio);
  s.join=AudioJoin::Unknown; assert(tick(5200)==AudioTxVerdict::NoAudio);
  s.join=AudioJoin::Voip; assert(tick(5400)==AudioTxVerdict::Idle);
  s.sdk_muted=s.mute_intent=false; s.sdk_level=25; assert(tick(5600)==AudioTxVerdict::Sending);
  assert(m.update(5800,false,s)==AudioTxVerdict::Idle);
  s.sdk_level=-1; for(int t=6000;t<14000;t+=200) assert(tick(t)==AudioTxVerdict::Idle);
  s.sdk_level=0; m.reset(); tick(0); assert(tick(5000)==AudioTxVerdict::Idle); // no counting gaps
  s.local_dbfs=std::numeric_limits<float>::quiet_NaN(); assert(tick(5200)==AudioTxVerdict::Idle);
  m.reset(); s.local_dbfs=-20; s.join=AudioJoin::Phone;
  for(int t=0;t<8000;t+=200) assert(tick(t)==AudioTxVerdict::Idle);
}
