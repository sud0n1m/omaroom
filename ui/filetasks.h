#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

// Serial file mutations preserve save/remove order across account changes.
// Destruction drains queued writes; tasks capture values, never UI objects.
class FileTasks {
 public:
  FileTasks() : worker_([this] {
    std::unique_lock lock(mutex_);
    for (;;) {
      wake_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
      if (tasks_.empty()) return;
      auto task = std::move(tasks_.front()); tasks_.pop_front();
      lock.unlock(); task(); lock.lock();
    }
  }) {}
  ~FileTasks() {
    { const std::lock_guard lock(mutex_); stopping_ = true; }
    wake_.notify_one(); worker_.join();
  }
  void post(std::function<void()> task) {
    { const std::lock_guard lock(mutex_); tasks_.push_back(std::move(task)); }
    wake_.notify_one();
  }
 private:
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::function<void()>> tasks_;
  bool stopping_ = false;
  std::thread worker_;
};
