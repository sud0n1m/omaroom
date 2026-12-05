#include "raw_subscription.h"
#include <cassert>
using zc::detail::RawSubscription;
using namespace std::chrono_literals;
int main() {
  RawSubscription r;
  const auto now=RawSubscription::Clock::now();
  assert(!r.due(now));
  assert(r.fail(true,false,360,now)==250);
  assert(!r.due(now+249ms) && r.due(now+250ms));
  assert(r.ceiling==1080);
  assert(r.fail(true,false,360,now+250ms)==1000);
  assert(r.ceiling==180);
  assert(r.fail(true,false,180,now+1250ms)==3000);
  assert(r.ceiling==90);
  for (int i=0;i<20;++i) assert(r.fail(true,false,90,now)==5000);
  assert(r.ceiling==90);
  r.success();
  assert(!r.due(now+1h) && r.ceiling==90); // geometry must not undo fallback
  assert(r.fail(false,true,90,now)==250);
  assert(!r.due(now+1h)); // only real permission denial waits on permission
  r.success();
  assert(r.fail(false,false,90,now)==250);
  assert(r.due(now+250ms)); // all other errors retry

  // A squeezed ceiling climbs back one class at a time once healthy.
  RawSubscription q;
  const auto t=RawSubscription::Clock::now();
  q.fail(true,false,180,t); q.fail(true,false,180,t+250ms);
  assert(q.ceiling==90);
  assert(!q.raise_due(360,t+1h)); // never while failing
  q.success();
  assert(!q.raise_due(360,t+250ms+29s) && q.raise_due(360,t+250ms+30s));
  assert(!q.raise_due(90,t+1h)); // nothing to gain: demand is already met
  q.raise(t+31s);
  assert(q.ceiling==180 && !q.raise_due(360,t+60s) && q.raise_due(360,t+61s));
  q.raise(t+61s);
  assert(q.ceiling==360 && !q.raise_due(360,t+1h)); // stops at demand
  assert(q.raise_due(1080,t+91s));
  q.raise(t+91s); q.raise(t+121s);
  assert(q.ceiling==1080 && !q.raise_due(1080,t+1h));
  // A failed raise falls straight back on the second refusal.
  RawSubscription f; f.fail(true,false,180,t); f.fail(true,false,180,t); f.success();
  f.raise(t+30s); assert(f.ceiling==180);
  f.fail(true,false,180,t+30s); f.fail(true,false,180,t+30s+250ms);
  assert(f.ceiling==90);
}
