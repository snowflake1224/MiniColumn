#pragma once
// A small fixed-size thread pool: std::thread workers, a mutex-protected FIFO task queue and a
// condition variable. submit() returns a std::future so results and exceptions flow back to the
// caller; no lock-free structures anywhere.
//
// Shutdown semantics: shutdown() (also run by the destructor) stops accepting new tasks, lets the
// workers finish everything already queued, then joins every thread. Nothing queued is dropped.
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <type_traits>
#include <vector>

#include "minicol/common/error.hpp"

namespace minicol {

class ThreadPool {
 public:
  /// `workers` must be >= 1.
  explicit ThreadPool(size_t workers);
  ~ThreadPool();
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  size_t worker_count() const noexcept { return workers_.size(); }

  /// Queues `f` and returns a future for its result. An exception thrown by `f` is captured
  /// and rethrown by future::get(). Throws ExecutionError if the pool has been shut down.
  template <class F>
  auto submit(F&& f) -> std::future<std::invoke_result_t<std::decay_t<F>>> {
    using R = std::invoke_result_t<std::decay_t<F>>;
    // std::function needs a copyable callable, packaged_task is move-only: hold it in a
    // shared_ptr.
    auto task = std::make_shared<std::packaged_task<R()>>(std::forward<F>(f));
    std::future<R> result = task->get_future();
    enqueue([task]() { (*task)(); });
    return result;
  }

  /// Finishes queued work, then joins all workers. Idempotent.
  void shutdown();

 private:
  void enqueue(std::function<void()> job);
  void worker_loop();

  std::vector<std::thread> workers_;
  std::queue<std::function<void()>> queue_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stopping_ = false;  // guarded by mutex_
};

}  // namespace minicol
