#pragma once

#include "zc/frame.h"
#include "cadence.h"
#include "playoutclock.h"
#include <QStringList>

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QSize>

#include <array>
#include <atomic>
#include <cstdint>
#include <chrono>
#include <functional>
#include <utility>

struct VideoFrame final {
  QByteArray y;
  QByteArray u;
  QByteArray v;
  QSize size;
  int rotation = 0;
  qint64 timestampUs = 0;
  quint64 sequence = 0;
  double dueMs = 0;
};

class FrameHub final {
 public:
  using Clock = std::chrono::steady_clock;
  explicit FrameHub(std::function<Clock::time_point()> now = Clock::now) : now_(std::move(now)) {}
  void setSmoothPlayout(bool enabled);
  bool pending(zc::UserId user, zc::StreamKind kind) const;
  // Presentation grid period (0 = every vsync); enables per-stream phase lock.
  void setPresentationPeriod(double ms);
  // Streams that received a frame since the previous call (GUI wakeup batch).
  QList<quint64> takeArrivals();
  // Of these streams, those with a queued or unread frame (presentation pump).
  QList<quint64> pendingAmong(const QList<quint64>& keys) const;
  // Highest source frame rate among these streams that delivered in the last
  // second (smoothed arrival intervals); 0 when none did.
  double maxSourceFps(const QList<quint64>& keys) const;
  void swapped();
  struct Statistics { quint64 copiedFrames, copiedBytes, droppedUnread, droppedBusy, droppedPinned; };
  std::function<void(zc::UserId,zc::StreamKind,qint64)> gapLogger;
  Statistics statistics() const;
  QStringList telemetry(double seconds);
  void uploaded(zc::UserId user, zc::StreamKind kind, quint64 sequence, double cpuMs);
  bool push(zc::UserId user, zc::StreamKind kind, const zc::Frame& frame, bool remote = true);
  bool latest(zc::UserId user, zc::StreamKind kind, quint64 after,
              VideoFrame* frame, bool* missing = nullptr) const;
  void clear();
  void setEnabled(bool enabled);
  void end(zc::UserId user, zc::StreamKind kind);
  void expect(zc::UserId user, zc::StreamKind kind);
  // Only presentation copies are reduced. SDK/outgoing buffers are untouched.
  void setPresentationTargets(const QHash<quint64,QSize>& targets, bool optimize);
  static quint64 key(zc::UserId user, zc::StreamKind kind);

 private:
  struct StreamBuffer final {
    // Three queued frames plus one displayed frame. Pinned external readers
    // prevent reuse; pixel storage is allocated only on size changes/warmup.
    std::array<VideoFrame, 4> frames;
    std::array<int,3> queue{};
    int head=0, queued=0;
    bool smoothing=false, awaitingSwap=false;
    omaroom::Cadence presentedIntervals;
    quint64 presentedSequence=0, lateDrops=0, overflowDrops=0;
    Clock::time_point lastPresented{};
    int published = -1;
    int next = 0;
    bool unread = false;
    bool arrived = false;  // Pushed since the last takeArrivals().
    double intervalEmaMs = 0;  // Smoothed source frame interval
    double phaseC = 0, phaseS = 0, phaseOffsetMs = 0;  // lockPhase() state
    bool phaseHold = false;
    omaroom::Cadence intervals, uploadCpu;
    omaroom::PlayoutClock clock;
    omaroom::PatternCounters pattern;
    quint64 delivered=0, uploaded=0, uploadSequence=0, unreadDrops=0, pinnedDrops=0, capped=0;
    QSize deliveredSize;
    std::chrono::steady_clock::time_point lastDelivery{}, lastGapLog{};
  };

  void lockPhase(StreamBuffer& stream, double latenessMs) const;
  double presentPeriodMs_ = 0;
  QHash<quint64,QSize> targets_;
  bool optimize_=false;
  mutable QMutex mutex_;
  mutable QHash<quint64, StreamBuffer> streams_;
  std::atomic<quint64> copiedFrames_{0}, copiedBytes_{0}, droppedUnread_{0}, droppedBusy_{0}, droppedPinned_{0};
  bool enabled_=true, smoothPlayout_=true;
  std::function<Clock::time_point()> now_;
  const bool decodePattern_=qEnvironmentVariableIntValue("OMAROOM_DECODE_PATTERN")==1;
  quint64 sequence_ = 0; // Monotonic across stream restarts (camera off/on).
};
