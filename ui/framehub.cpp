#include "framehub.h"
#include "zc/video_source.h"

#include <QMutexLocker>

#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

namespace {

bool copyPlane(QByteArray* destination, const uint8_t* source,
               size_t sourceStride, uint32_t width, uint32_t height, bool half) {
  if (source == nullptr || sourceStride < width) {
    return false;
  }
  const auto byteCount = static_cast<quint64>(width) * height;
  if (byteCount > static_cast<quint64>(std::numeric_limits<qsizetype>::max())) {
    return false;
  }
  const auto count = static_cast<qsizetype>(byteCount);
  if (destination->capacity() < count) *destination = QByteArray(count, Qt::Uninitialized);
  else destination->resize(count);
  auto* target = reinterpret_cast<uint8_t*>(destination->data());
  for (uint32_t row = 0; row < height; ++row) {
    auto* out=target+static_cast<size_t>(row)*width;
    const auto* in=source+static_cast<size_t>(row)*(half?2U:1U)*sourceStride;
    if (!half) std::memcpy(out,in,width);
    else {
      // 2x2 box filter, not decimation: preserve average energy/avoid aliasing.
      const auto* below=in+sourceStride;
      for (uint32_t x=0;x<width;++x)
        out[x]=static_cast<uint8_t>((unsigned(in[2*x])+in[2*x+1]+below[2*x]+below[2*x+1]+2)/4);
    }
  }
  return true;
}

}  // namespace

quint64 FrameHub::key(zc::UserId user, zc::StreamKind kind) {
  return (static_cast<quint64>(user) << 8U) |
         static_cast<quint64>(static_cast<uint8_t>(kind));
}

bool FrameHub::push(zc::UserId user, zc::StreamKind kind,
                    const zc::Frame& frame, bool remote) {
  if (frame.width == 0 || frame.height == 0 || (frame.width & 1U) != 0U ||
      (frame.height & 1U) != 0U || !frame.y || !frame.u || !frame.v ||
      frame.y_stride < frame.width || frame.uv_stride < frame.width / 2U ||
      frame.width > uint32_t(std::numeric_limits<int>::max()) ||
      frame.height > uint32_t(std::numeric_limits<int>::max())) {
    return false;
  }

  // SDK callbacks must never wait for rendering. If the render thread is
  // taking the newest slot, discard this frame instead of growing a queue.
  std::unique_lock lock(mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    ++droppedBusy_;
    return false;
  }
  if (!enabled_) return false;
  const auto streamKey=key(user,kind);
  StreamBuffer& stream = streams_[streamKey];
  const auto now=now_();
  const auto arrival=frame.timestamp_us>0?Clock::time_point(std::chrono::microseconds(frame.timestamp_us)):now;
  stream.clock.observe(frame.sender_timestamp_ms,
    std::chrono::duration<double,std::milli>(arrival.time_since_epoch()).count());
  ++stream.delivered; stream.deliveredSize=QSize(frame.width,frame.height);
  if (decodePattern_ && user!=0) stream.pattern.add(zc::decode_test_pattern(frame));
  if (stream.lastDelivery.time_since_epoch().count()) {
    const double interval=std::chrono::duration<double,std::milli>(arrival-stream.lastDelivery).count();
    stream.intervals.add(interval);
    if (interval>0 && interval<500)  // Ignore outages; they are not the source rate.
      stream.intervalEmaMs=stream.intervalEmaMs>0?0.9*stream.intervalEmaMs+0.1*interval:interval;
    const auto gap=std::chrono::duration_cast<std::chrono::milliseconds>(arrival-stream.lastDelivery).count();
    if (gap>1000 && (stream.lastGapLog.time_since_epoch().count()==0 || now-stream.lastGapLog>=std::chrono::seconds(10))) {
      if (gapLogger) gapLogger(user,kind,gap);
      stream.lastGapLog=now;
    }
  }
  stream.lastDelivery=arrival;
  const bool smoothing=smoothPlayout_ && remote && user!=0 && kind!=zc::StreamKind::Preview && stream.clock.valid;
  if (stream.smoothing!=smoothing) {
    stream.queued=stream.head=0; stream.unread=false;
    stream.smoothing=smoothing; stream.awaitingSwap=false;
  }
  QSize display=targets_.value(streamKey);
  if ((frame.rotation/90)%2) display.transpose();
  const double scale=display.isEmpty()?1.0:std::min(double(display.width())/frame.width,double(display.height())/frame.height);
  // Keep at least one uploaded texel per displayed device pixel. A 2x step
  // needs dimensions divisible by four so both I420 chroma planes stay exact.
  const bool half=optimize_ && !display.isEmpty() && scale<=0.5 && frame.width%4==0 && frame.height%4==0;
  const uint32_t width=frame.width/(half?2U:1U), height=frame.height/(half?2U:1U);
  // One pending frame in bypass, three in playout. Backpressure is checked
  // before allocation or touching callback pixels, including when GUI is blocked.
  if (smoothing && stream.queued==3) {
    // Backpressure never steals an on-time queued frame. More than one frame
    // late may be discarded to admit fresh data; otherwise drop the new input.
    const auto& oldest=stream.frames[static_cast<size_t>(stream.queue[static_cast<size_t>(stream.head)])];
    const double localMs=std::chrono::duration<double,std::milli>(now.time_since_epoch()).count()-stream.phaseOffsetMs;
    if (localMs-oldest.dueMs>stream.clock.cadence) {
      stream.head=(stream.head+1)%3; --stream.queued; ++stream.lateDrops;
    } else { ++stream.overflowDrops; return false; }
  }
  // Per-vsync (legacy): drop the new frame before copying while the last is
  // unread. On a presentation grid the newest frame wins instead: keeping
  // the older one would show stale frames and, for a stream arriving near
  // the tick boundary, drop every frame that crosses it.
  if (!smoothing && stream.unread) {
    ++droppedUnread_; ++stream.unreadDrops;
    if (presentPeriodMs_<=0) return false;
  }
  const auto writable = [](const QByteArray& plane) { return plane.isEmpty() || plane.isDetached(); };
  int slot = -1;
  const int poolSize=smoothing?4:3;
  for (int offset = 0; offset < poolSize; ++offset) {
    const int candidate = (stream.next + offset) % poolSize;
    bool reserved=smoothing && candidate==stream.published;
    for (int i=0;i<stream.queued;++i)
      reserved=reserved || candidate==stream.queue[static_cast<size_t>((stream.head+i)%3)];
    if (reserved) continue;
    const auto& available = stream.frames[static_cast<size_t>(candidate)];
    if (writable(available.y) && writable(available.u) && writable(available.v)) { slot = candidate; break; }
  }
  // Never detach (copy old pixels) just to overwrite them. GPU staging or a
  // delayed duplicate view may still hold all slots: drop without a plane copy.
  if (slot < 0) { ++droppedPinned_; ++stream.pinnedDrops; return false; }
  VideoFrame& target = stream.frames[static_cast<size_t>(slot)];
  const uint32_t chromaWidth = width / 2U;
  const uint32_t chromaHeight = height / 2U;
  if (!copyPlane(&target.y, frame.y, frame.y_stride, width, height, half) ||
      !copyPlane(&target.u, frame.u, frame.uv_stride, chromaWidth, chromaHeight, half) ||
      !copyPlane(&target.v, frame.v, frame.uv_stride, chromaWidth, chromaHeight, half)) {
    return false;
  }
  target.size = QSize(static_cast<int>(width), static_cast<int>(height));
  target.rotation = frame.rotation;
  target.timestampUs = frame.timestamp_us;
  target.sequence = ++sequence_;
  target.dueMs=smoothing?std::min(stream.clock.due(),std::chrono::duration<double,std::milli>(now.time_since_epoch()).count()+100.0):0;
  if (smoothing) {
    stream.queue[static_cast<size_t>((stream.head+stream.queued)%3)]=slot;
    ++stream.queued;
  } else stream.published = slot;
  stream.next = (slot + 1) % poolSize;
  stream.unread = !smoothing;
  stream.arrived = true;
  ++copiedFrames_;
  copiedBytes_ += quint64(width) * height * 3 / 2;
  return true;
}

bool FrameHub::latest(zc::UserId user, zc::StreamKind kind, quint64 after,
                      VideoFrame* frame, bool* missing) const {
  if (missing) *missing=false;
  if (frame == nullptr) {
    return false;
  }
  // A producer holds the lock only while copying one frame (microseconds;
  // ~0.3 ms for 1080p). Wait that long rather than miss this presentation
  // tick: on a 30 Hz grid a miss costs a whole frame interval, and streams
  // whose arrival phase matches the tick would collide every frame.
  std::unique_lock lock(mutex_, std::chrono::milliseconds(4));
  if (!lock.owns_lock()) {
    return false;
  }
  const auto iterator = streams_.find(key(user, kind));
  if (iterator == streams_.end()) {
    if (missing) *missing=true;
    return false;
  }
  auto& s=*iterator;
  if (s.smoothing && s.queued && !s.awaitingSwap) {
    const double actual=std::chrono::duration<double,std::milli>(now_().time_since_epoch()).count();
    // On a presentation grid, compare due times against this stream's own
    // phase-locked boundary (see lockPhase) instead of the tick itself.
    const double now=actual-s.phaseOffsetMs;
    while (s.queued>1) {
      const auto& first=s.frames[static_cast<size_t>(s.queue[static_cast<size_t>(s.head)])];
      const auto& second=s.frames[static_cast<size_t>(s.queue[static_cast<size_t>((s.head+1)%3)])];
      if (now-first.dueMs<=s.clock.cadence || second.dueMs>now) break;
      s.head=(s.head+1)%3; --s.queued; ++s.lateDrops;
    }
    const int first=s.queue[static_cast<size_t>(s.head)];
    if (s.frames[static_cast<size_t>(first)].dueMs<=now) {
      lockPhase(s,actual-s.frames[static_cast<size_t>(first)].dueMs);
      s.awaitingSwap=true;
      s.published=first; s.head=(s.head+1)%3; --s.queued;
    }
  }
  if (s.published<0) {
    if (missing) *missing=!s.queued;
    return false;
  }
  const VideoFrame& newest = iterator->frames[static_cast<size_t>(iterator->published)];
  if (newest.sequence <= after) {
    return false;
  }
  *frame = newest;
  iterator->unread = false;
  return true;
}

void FrameHub::expect(zc::UserId user, zc::StreamKind kind) {
  QMutexLocker locker(&mutex_);
  if (!enabled_) return;
  auto& stream=streams_[key(user,kind)];
  if (!stream.lastDelivery.time_since_epoch().count()) stream.lastDelivery=now_();
}

void FrameHub::end(zc::UserId user, zc::StreamKind kind) {
  QMutexLocker locker(&mutex_);
  streams_.remove(key(user, kind));
}

void FrameHub::clear() {
  QMutexLocker locker(&mutex_);
  streams_.clear();
}

FrameHub::Statistics FrameHub::statistics() const {
  return {copiedFrames_.load(), copiedBytes_.load(), droppedUnread_.load(),
          droppedBusy_.load(), droppedPinned_.load()};
}

void FrameHub::setPresentationTargets(const QHash<quint64,QSize>& targets, bool optimize) {
  QMutexLocker locker(&mutex_);
  targets_=targets;
  optimize_=optimize;
}

void FrameHub::setEnabled(bool enabled) {
  QMutexLocker locker(&mutex_);
  enabled_=enabled;
  if (!enabled) streams_.clear();
}

void FrameHub::uploaded(zc::UserId user, zc::StreamKind kind, quint64 sequence, double cpuMs) {
  QMutexLocker lock(&mutex_);
  auto it=streams_.find(key(user,kind));
  if (it!=streams_.end() && it->uploadSequence!=sequence) { ++it->uploaded; it->uploadSequence=sequence; it->uploadCpu.add(cpuMs); }
}
void FrameHub::setSmoothPlayout(bool enabled) {
  QMutexLocker lock(&mutex_);
  if (smoothPlayout_==enabled) return;
  smoothPlayout_=enabled;
  for (auto& s:streams_) {
    // Switching off exposes the newest pending frame immediately.
    if (s.queued) s.published=s.queue[static_cast<size_t>((s.head+s.queued-1)%3)];
    s.head=s.queued=0; s.smoothing=false; s.unread=false; s.awaitingSwap=false;
  }
}
bool FrameHub::pending(zc::UserId user, zc::StreamKind kind) const {
  std::unique_lock lock(mutex_,std::try_to_lock);
  if (!lock.owns_lock()) return true; // retry at next swap on producer contention
  const auto it=streams_.constFind(key(user,kind));
  return it!=streams_.cend() && (it->queued || it->unread);
}
// Frames are presented on ticks P apart. A stream's lateness at presentation
// (tick minus due time) settles at a phase lambda in [0,P). Deciding "due by
// this tick?" right at lambda~0 flips frames between neighbouring ticks on
// +-1 ms of jitter, which backs the queue up and drops frames. Track lambda as
// a circular mean and keep this stream's decision boundary half a tick away
// from it, so jitter up to P/2 no longer changes which tick shows a frame.
void FrameHub::lockPhase(StreamBuffer& s, double latenessMs) const {
  if (presentPeriodMs_<=0) { s.phaseOffsetMs=0; s.phaseC=s.phaseS=0; return; }
  const double p=presentPeriodMs_, angle=2*M_PI*std::fmod(std::fmod(latenessMs,p)+p,p)/p;
  constexpr double alpha=0.15;
  s.phaseC=(1-alpha)*s.phaseC+alpha*std::cos(angle);
  s.phaseS=(1-alpha)*s.phaseS+alpha*std::sin(angle);
  if (std::hypot(s.phaseC,s.phaseS)<0.3) return;  // No stable phase (yet): keep the boundary.
  double lambda=std::atan2(s.phaseS,s.phaseC)/(2*M_PI)*p;
  if (lambda<0) lambda+=p;
  // A frame cannot be shown before it arrives (due ~ arrival + playout
  // target), so the boundary may only move later. Due well before the tick
  // (lambda >= P/2): keep that tick. Due just before it: hold one more tick.
  // Hysteresis of P/8 keeps a drifting phase from flipping between the two.
  if (lambda>p*5/8) s.phaseHold=false;
  else if (lambda<p*3/8) s.phaseHold=true;
  s.phaseOffsetMs=s.phaseHold?lambda+p/2:lambda-p/2;
}
void FrameHub::setPresentationPeriod(double ms) {
  QMutexLocker lock(&mutex_);
  if (presentPeriodMs_==ms) return;
  presentPeriodMs_=ms;
  for (auto& s:streams_) { s.phaseOffsetMs=0; s.phaseC=s.phaseS=0; }
}
QList<quint64> FrameHub::takeArrivals() {
  QMutexLocker lock(&mutex_);
  QList<quint64> keys;
  for (auto it=streams_.begin();it!=streams_.end();++it)
    if (std::exchange(it->arrived,false)) keys.append(it.key());
  return keys;
}
double FrameHub::maxSourceFps(const QList<quint64>& keys) const {
  QMutexLocker lock(&mutex_);
  const auto now=now_();
  double fps=0;
  for (const auto key:keys) {
    const auto it=streams_.constFind(key);
    if (it==streams_.cend() || now-it->lastDelivery>std::chrono::seconds(1)) continue;
    // Prefer the sender's own cadence (timestamps): a starved local thread
    // stretches arrival intervals but not the rate the camera actually sends.
    const double interval=it->smoothing && it->clock.valid && it->clock.cadence>0 ? it->clock.cadence : it->intervalEmaMs;
    if (interval>0) fps=std::max(fps,1000.0/interval);
  }
  return fps;
}
QList<quint64> FrameHub::pendingAmong(const QList<quint64>& keys) const {
  QList<quint64> result;
  std::unique_lock lock(mutex_,std::chrono::milliseconds(4));
  if (!lock.owns_lock()) return keys;  // Producer contention: retry them next tick.
  for (const auto key:keys) {
    const auto it=streams_.constFind(key);
    if (it!=streams_.cend() && (it->queued || it->unread)) result.append(key);
  }
  return result;
}
void FrameHub::swapped() {
  QMutexLocker lock(&mutex_);
  const auto now=now_();
  for (auto& s:streams_) {
    s.awaitingSwap=false;
    if (!s.uploadSequence || s.presentedSequence==s.uploadSequence) continue;
    if (s.lastPresented.time_since_epoch().count())
      s.presentedIntervals.add(std::chrono::duration<double,std::milli>(now-s.lastPresented).count());
    s.lastPresented=now; s.presentedSequence=s.uploadSequence;
  }
}
QStringList FrameHub::telemetry(double seconds) {
  QMutexLocker lock(&mutex_);
  QStringList lines;
  for (auto it=streams_.begin();it!=streams_.end();++it) {
    auto& s=it.value(); const auto& p=s.pattern;
    lines << QString("user=%1 kind=%2 seconds=%3 delivered_fps=%4 uploaded_fps=%5 interval_p50_ms=%6 interval_p95_ms=%7 interval_max_ms=%8 size=%9x%10 unread=%11 pinned=%12 capped=%13 decoded=%14 invalid=%15 dropped=%16 duplicated=%17 resets=%18 counter_gap_p50=%19 counter_gap_p95=%20 counter_gap_max=%21")
      .arg(it.key()>>8).arg((it.key()&255)==static_cast<unsigned>(zc::StreamKind::Share)?"share":(it.key()>>8)==0?"self":"video")
      .arg(seconds,0,'f',3).arg(double(s.delivered)/seconds,0,'f',2).arg(double(s.uploaded)/seconds,0,'f',2)
      .arg(s.intervals.percentile(.5),0,'f',2).arg(s.intervals.percentile(.95),0,'f',2).arg(s.intervals.maximum,0,'f',2)
      .arg(s.deliveredSize.width()).arg(s.deliveredSize.height()).arg(s.unreadDrops).arg(s.pinnedDrops).arg(s.capped)
      .arg(p.decoded).arg(p.invalid).arg(p.dropped).arg(p.duplicated).arg(p.resets)
      .arg(p.gaps.percentile(.5)).arg(p.gaps.percentile(.95)).arg(p.gaps.maximum);
    lines.last()+=QString(" upload_p95_ms=%1").arg(s.uploadCpu.percentile(.95),0,'f',3);
    lines.last()+=QString(" ts_unit=ms ts_rate=%1 ts_samples=%2 ts_interval_p50_ms=%3 ts_interval_p95_ms=%4 ts_interval_max_ms=%5 arrival_ts_jitter_p50_ms=%6 arrival_ts_jitter_p95_ms=%7 ts_invalid=%8")
      .arg(s.clock.rate,0,'f',5).arg(s.clock.timestamps.count)
      .arg(s.clock.timestamps.percentile(.5),0,'f',2).arg(s.clock.timestamps.percentile(.95),0,'f',2).arg(s.clock.timestamps.maximum,0,'f',2)
      .arg(s.clock.jitter.percentile(.5),0,'f',2).arg(s.clock.jitter.percentile(.95),0,'f',2).arg(s.clock.invalid);
    lines.last()+=QString(" presented_samples=%1 presented_interval_p50_ms=%2 presented_interval_p95_ms=%3 presented_interval_max_ms=%4 target_delay_ms=%5 playout=%6 queued=%7 late_drops=%8 overflow_drops=%9")
      .arg(s.presentedIntervals.count).arg(s.presentedIntervals.percentile(.5),0,'f',2)
      .arg(s.presentedIntervals.percentile(.95),0,'f',2).arg(s.presentedIntervals.maximum,0,'f',2)
      .arg(s.smoothing?s.clock.target:0,0,'f',2).arg(s.smoothing?"smooth":"arrival").arg(s.queued).arg(s.lateDrops).arg(s.overflowDrops);
    s.presentedIntervals.clear(); s.lateDrops=s.overflowDrops=0;
    lines.last()+=QString(" ts_raw_delta_p50=%1 ts_raw_delta_p95=%2 ts_raw_delta_max=%3 ts_tick_ms_ratio=%4 jitter_samples=%5")
      .arg(s.clock.rawDeltas.percentile(.5),0,'f',2).arg(s.clock.rawDeltas.percentile(.95),0,'f',2).arg(s.clock.rawDeltas.maximum,0,'f',2)
      .arg(s.clock.localElapsed>0?s.clock.rawElapsed/s.clock.localElapsed:0,0,'f',5).arg(s.clock.jitter.count);
    s.clock.clearStats();
    s.uploadCpu.clear();
    s.delivered=s.uploaded=s.unreadDrops=s.pinnedDrops=s.capped=0; s.intervals.clear(); s.pattern.clear();
  }
  return lines;
}
