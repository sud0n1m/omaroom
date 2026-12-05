#include "framehub.h"
#include <cassert>
#include <cstdio>
#include <vector>
#include <cmath>
#include <set>
#include <map>
#include <algorithm>

// Offline fake producer: same ephemeral I420 FrameSink callback contract as
// FakeClient/SDK. Virtual time avoids sleeps and makes every vsync reproducible.
struct Sink : zc::FrameSink {
  FrameHub& hub;
  explicit Sink(FrameHub& h):hub(h) {}
  void on_frame(zc::UserId id, zc::StreamKind kind, const zc::Frame& f) override { hub.push(id,kind,f); }
  void on_stream_end(zc::UserId id, zc::StreamKind kind) override { hub.end(id,kind); }
};
struct FakeJitterBackend {
  struct Event { double arrival; uint64_t stamp; };
  std::vector<Event> events;
  uint8_t pixels[24]{};
  explicit FakeJitterBackend(bool outages) {
    double previous=0;
    for (unsigned i=0;i<1800;++i) {
      const double jitter=i%8==4?34:0;
      double arrival=1000+i*(1000.0/30)+jitter;
      if (outages && i%300==150) arrival+=117; // 150-ms interval
      arrival=std::max(arrival,previous+.01); previous=arrival;
      events.push_back({arrival,100000+static_cast<uint64_t>(std::llround(i*1000.0/30))});
    }
  }
  void deliver(size_t index, Sink& sink, zc::StreamKind kind, bool timestamps=true, zc::UserId id=2) {
    const auto& e=events[index];
    zc::Frame f{4,4,pixels,pixels+16,pixels+20,4,2,0,static_cast<int64_t>(e.arrival*1000),timestamps?e.stamp:0};
    sink.on_frame(id,kind,f);
  }
};

void replay(bool enabled, bool timestamps, bool outages, zc::StreamKind kind, zc::UserId user=2) {
  double time=1000;
  FrameHub hub([&] { return FrameHub::Clock::time_point(std::chrono::microseconds(static_cast<int64_t>(time*1000))); });
  hub.setSmoothPlayout(enabled);
  Sink sink(hub);
  FakeJitterBackend backend(outages);
  size_t next=0; quint64 sequence=0; double last=0, maxDelay=0;
  omaroom::Cadence arrivals,presentations;
  unsigned presented=0;
  std::set<const char*> storage;
  for (double vsync=1000;vsync<61500;vsync+=1000.0/60) {
    while (next<backend.events.size() && backend.events[next].arrival<=vsync) {
      time=backend.events[next].arrival;
      if (next) arrivals.add(time-backend.events[next-1].arrival);
      backend.deliver(next++,sink,kind,timestamps,user);
    }
    time=vsync;
    VideoFrame frame;
    if (hub.latest(user,kind,0,&frame) && frame.sequence!=sequence) {
      storage.insert(frame.y.constData());
      // An additional view must observe the same selected frame this vsync.
      VideoFrame duplicate;
      assert(hub.latest(user,kind,0,&duplicate));
      assert(duplicate.sequence==frame.sequence);
      if (last) presentations.add(time-last);
      last=time; sequence=frame.sequence; ++presented;
      hub.uploaded(user,kind,sequence,0);
    }
    hub.swapped();
    if (frame.dueMs) assert(frame.dueMs-double(frame.timestampUs)/1000<=100.001);
    if (static_cast<int>(vsync)%1000<17) {
      for (const auto& line:hub.telemetry(1)) {
        const auto field=line.split("target_delay_ms=").last().split(' ').first();
        maxDelay=std::max(maxDelay,field.toDouble());
      }
    }
  }
  const bool smooth=enabled && timestamps && user!=0 && kind!=zc::StreamKind::Preview;
  std::printf("%s timestamps=%d outages=%d kind=%d user=%u: arrival p95=%.2f max=%.2f; presented p50=%.2f p95=%.2f max=%.2f; count=%u target_max=%.2f\n",
    enabled?"on":"off",timestamps,outages,int(kind),user,arrivals.percentile(.95),arrivals.maximum,
    presentations.percentile(.5),presentations.percentile(.95),presentations.maximum,presented,maxDelay);
  assert(presented>(smooth?1700U:1500U)); // no starvation / silently discarding most input
  assert(last>60900); // queue drains after arrivals stop
  assert(maxDelay<=100);
  assert(storage.size()<=(smooth?4U:3U));
  assert(presentations.maximum<(outages?220:120));
  if (smooth) { assert(presentations.percentile(.95)<=40); assert(maxDelay>=33); }
  else { assert(maxDelay==0); assert(presentations.percentile(.95)>40); }
}

void lifecycle() {
  double time=1000;
  FrameHub hub([&] { return FrameHub::Clock::time_point(std::chrono::microseconds(static_cast<int64_t>(time*1000))); });
  uint8_t bytes[24]{};
  zc::Frame f{4,4,bytes,bytes+16,bytes+20,4,2,0,0,10000};
  VideoFrame shown;
  auto send=[&](uint64_t stamp,double arrival) {
    time=arrival; f.sender_timestamp_ms=stamp; f.timestamp_us=static_cast<int64_t>(time*1000);
    return hub.push(2,zc::StreamKind::Share,f);
  };
  // Learn a 34-ms jitter budget with monotonic callback arrivals.
  double arrival=1000;
  for (unsigned i=0;i<60;++i) {
    arrival=std::max(arrival,1000.0+i*33+(i%4==2?34:0));
    send(10000+i*33,arrival);
    if (hub.latest(2,zc::StreamKind::Share,0,&shown)) hub.uploaded(2,zc::StreamKind::Share,shown.sequence,0);
    hub.swapped();
  }
  hub.setSmoothPlayout(false);
  assert(hub.latest(2,zc::StreamKind::Share,0,&shown));
  hub.setSmoothPlayout(true);
  const auto old=shown.sequence;
  assert(send(11980,2980));
  time=2980;
  assert(hub.latest(2,zc::StreamKind::Share,0,&shown));
  assert(shown.sequence==old); // held before due time
  assert(hub.pending(2,zc::StreamKind::Share));
  assert(send(11981,2981));
  assert(send(11982,2982));
  const auto copied=hub.statistics().copiedBytes;
  assert(!send(11983,2983)); // fixed three-frame queue; no allocation/copy
  assert(hub.statistics().copiedBytes==copied);
  assert(hub.telemetry(1).join(' ').contains("queued=3"));
  hub.setSmoothPlayout(false);
  assert(hub.latest(2,zc::StreamKind::Share,old,&shown)); // immediate A/B flush
  hub.setSmoothPlayout(true);
  assert(send(1,3013)); // sender reset -> immediate fallback
  assert(hub.latest(2,zc::StreamKind::Share,shown.sequence,&shown));
  assert(shown.dueMs==0);
  assert(send(1,3046)); // repeated timestamp -> fallback
  assert(hub.latest(2,zc::StreamKind::Share,shown.sequence,&shown));
  assert(shown.dueMs==0);
  assert(send(0,3079));
  assert(hub.latest(2,zc::StreamKind::Share,shown.sequence,&shown));
  assert(shown.dueMs==0);
  hub.end(2,zc::StreamKind::Share);
  bool missing=false;
  assert(!hub.pending(2,zc::StreamKind::Share));
  assert(!hub.latest(2,zc::StreamKind::Share,0,&shown,&missing) && missing);
  assert(send(0,3112));
  hub.setEnabled(false);
  assert(!hub.pending(2,zc::StreamKind::Share));
  assert(!send(0,3145));
}

// Presentation grid (AppController ticks every 2 vsyncs = 33.3 ms). Due
// times follow sender timestamps, so arrival jitter is absorbed; what moves
// is the tick (timer granularity, event-loop latency). Thirty 30 fps streams
// at phases ~1.1 ms apart guarantee some sit on the tick boundary; ticks
// jitter +-2 ms. Returns late drops plus ticks that showed no new frame
// (after a 1 s warmup) and checks the phase lock removes both.
unsigned gridReplay(bool phaseLock) {
  constexpr double period=1000.0/30, tick=1000.0/30;
  constexpr zc::UserId first=2, last=31;
  double time=0;
  FrameHub hub([&] { return FrameHub::Clock::time_point(std::chrono::microseconds(static_cast<int64_t>(time*1000))); });
  hub.setSmoothPlayout(true);
  hub.setPresentationPeriod(phaseLock?tick:0);
  Sink sink(hub);
  uint8_t pixels[24]{};
  struct Arrival { double at; zc::UserId user; uint64_t stamp; };
  std::vector<Arrival> arrivals;
  uint32_t seed=12345;
  auto jitter=[&](double range) { seed=seed*1664525U+1013904223U; return (double(seed>>8)/double(1U<<24)-.5)*range; };
  for (zc::UserId user=first;user<=last;++user)
    for (unsigned i=0;i<300;++i)
      arrivals.push_back({1000+i*period+(user-first)*period/(last-first+1)+jitter(1),user,50000+static_cast<uint64_t>(std::llround(i*period))});
  std::sort(arrivals.begin(),arrivals.end(),[](const auto& a,const auto& b){ return a.at<b.at; });
  std::map<zc::UserId,quint64> shown;
  size_t next=0; unsigned late=0, missedTicks=0;
  for (double grid=1000;grid<1000+300*period;grid+=tick) {
    const double t=grid+jitter(4);
    while (next<arrivals.size() && arrivals[next].at<=t) {
      const auto& a=arrivals[next++]; time=a.at;
      zc::Frame f{4,4,pixels,pixels+16,pixels+20,4,2,0,static_cast<int64_t>(a.at*1000),a.stamp};
      sink.on_frame(a.user,zc::StreamKind::Video,f);
    }
    time=t;
    for (zc::UserId user=first;user<=last;++user) {
      VideoFrame frame;
      const bool fresh=hub.latest(user,zc::StreamKind::Video,0,&frame) && frame.sequence!=shown[user];
      if (fresh) { shown[user]=frame.sequence; hub.uploaded(user,zc::StreamKind::Video,frame.sequence,0); }
      if (grid>2000 && grid<1000+290*period && !fresh) ++missedTicks;
    }
    hub.swapped();
    if (grid<2000) hub.telemetry(1);  // discard warmup counters
  }
  for (const auto& line:hub.telemetry(1)) late+=line.split("late_drops=").last().split(' ').first().toUInt();
  std::printf("grid phaseLock=%d: late drops %u, stream-ticks without a new frame %u\n",phaseLock,late,missedTicks);
  if (phaseLock) { assert(late==0); assert(missedTicks==0); }
  return late+missedTicks;
}

// Arrival mode (no sender timestamps, e.g. self preview): two frames before
// one read. Per-vsync keeps the first (drop before copy); on a presentation
// grid the newest wins so a tick never shows a stale frame.
void arrivalNewestWins() {
  for (const bool grid:{false,true}) {
    double time=1000;
    FrameHub hub([&] { return FrameHub::Clock::time_point(std::chrono::microseconds(static_cast<int64_t>(time*1000))); });
    hub.setPresentationPeriod(grid?1000.0/30:0);
    uint8_t first[24], second[24];
    std::fill(std::begin(first),std::end(first),uint8_t(10));
    std::fill(std::begin(second),std::end(second),uint8_t(200));
    zc::Frame a{4,4,first,first+16,first+20,4,2,0,1000000,0}, b{4,4,second,second+16,second+20,4,2,0,1020000,0};
    assert(hub.push(2,zc::StreamKind::Video,a));
    time=1020;
    assert(hub.push(2,zc::StreamKind::Video,b)==grid);
    VideoFrame shown;
    assert(hub.latest(2,zc::StreamKind::Video,0,&shown));
    assert(uint8_t(shown.y[0])==(grid?200:10));
  }
}

int main() {
  arrivalNewestWins();
  // Without the lock the stream on the tick boundary drops/repeats frames;
  // this proves the replay exercises the failure the lock removes.
  assert(gridReplay(false)>0);
  gridReplay(true);
  lifecycle();
  for (auto kind:{zc::StreamKind::Video,zc::StreamKind::Share}) {
    replay(true,true,false,kind);
    replay(true,true,true,kind);
    replay(false,true,true,kind);
    replay(true,false,true,kind);
  }
  replay(true,true,false,zc::StreamKind::Video,0);
  replay(true,true,false,zc::StreamKind::Preview,2);
}
