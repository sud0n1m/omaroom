#include "playoutclock.h"
#include <cassert>
#include <cmath>
int main() {
  omaroom::PlayoutClock clock;
  for (unsigned i=0;i<180;++i) clock.observe(100000+i*33,50000+i*33+(i%10==5?34:0));
  assert(clock.valid);
  assert(clock.timestamps.percentile(.95)==33);
  assert(clock.jitter.percentile(.95)==34);
  assert(clock.target==34);
  assert(std::abs(clock.rate-1)<.01);
  clock.observe(0,60000);
  assert(!clock.valid && clock.target==0);
  clock.observe(123,60033);
  clock.observe(122,60066); // backwards, reset/wrap: fallback, never huge delay
  assert(!clock.valid);
  for (unsigned i=0;i<10;++i) clock.observe(155+i*33,60099+i*33);
  assert(clock.valid && clock.target<=100);
  omaroom::PlayoutClock wrap;
  wrap.observe(UINT64_MAX-66,1000);
  wrap.observe(UINT64_MAX-33,1033);
  wrap.observe(1,1066);
  assert(!wrap.valid && wrap.target==0);
  for (unsigned i=1;i<8;++i) wrap.observe(1+i*33,1066+i*33);
  assert(wrap.valid && wrap.due()<1400);
  omaroom::PlayoutClock budget;
  double arrival=1000;
  for (unsigned i=0;i<180;++i) {
    arrival=std::max(arrival,1000.0+i*33+(i%20==10?180:0));
    budget.observe(10000+i*33,arrival);
    assert(budget.target<=100);
  }
  assert(budget.target==100);
  omaroom::PlayoutClock uneven;
  uint64_t stamp=10000;
  for (unsigned i=0;i<180;++i) {
    stamp+=i%8==0?67:33;
    uneven.observe(stamp,static_cast<double>(stamp)+5000);
  }
  assert(uneven.timestamps.percentile(.95)==67);
  assert(uneven.jitter.percentile(.95)==0 && uneven.target==0);
  omaroom::PlayoutClock wrongUnit;
  for (unsigned i=0;i<60;++i) wrongUnit.observe(100000+i*33000,1000+i*33);
  assert(!wrongUnit.valid);
  assert(wrongUnit.rawDeltas.percentile(.5)==33000);
  assert(wrongUnit.rawElapsed/wrongUnit.localElapsed==1000);
  omaroom::PlayoutClock drift;
  for (unsigned i=0;i<10000;++i) drift.observe(1000+i*33,5000+i*33.0033);
  assert(drift.valid && drift.target<1);
  assert(std::abs(drift.due()-(5000+9999*33.0033))<2);
}
