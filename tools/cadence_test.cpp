#include "cadence.h"
#include <cassert>
int main() {
  omaroom::Cadence c;
  assert(c.percentile(.95)==0);
  for (int i=1;i<=100;++i) c.add(i);
  assert(c.percentile(.5)==50 && c.percentile(.95)==95 && c.maximum==100);
  for (int i=0;i<2048;++i) c.add(1);
  assert(c.percentile(.95)==1 && c.maximum==100 && c.count==2148);
  c.clear(); assert(c.count==0 && c.maximum==0);
  omaroom::PatternCounters p;
  for (int n:{65534,65535,0,0,3,-1,1}) p.add(n);
  assert(p.decoded==6 && p.dropped==2 && p.duplicated==1 && p.invalid==1 && p.resets==1);
  assert(p.gaps.maximum==3);
  p.clear(); p.add(2); assert(p.dropped==0 && p.decoded==1 && p.gaps.maximum==1);
}
