#include "minicol/concurrency/thread_pool.hpp"

#include <stdexcept>

namespace minicol {

ThreadPool::ThreadPool(size_t workers) {
  if (workers == 0) throw std::invalid_argument("ThreadPool needs at least one worker");
  workers_.reserve(workers);
  for (size_t i = 0; i < workers; ++i) workers_.emplace_back([this] { worker_loop(); });
}

ThreadPool::~ThreadPool() {
  shutdown();
}

void ThreadPool::enqueue(std::function<void()> job) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) throw ExecutionError("ThreadPool: submit() after shutdown");
    queue_.push(std::move(job));
  }
  wake_.notify_one();
}

void ThreadPool::worker_loop() {
  for (;;) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      // Sleep until there is work or we are told to stop. The predicate form of wait() guards
      // against spurious wake-ups and lost notifications.
      wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) return;  // stopping_ and nothing left to drain
      job = std::move(queue_.front());
      queue_.pop();
    }
    job();  // run outside the lock; packaged_task stores any exception in its future
  }
}

void ThreadPool::shutdown() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  wake_.notify_all();
  for (auto& t : workers_) {
    if (t.joinable()) t.join();
  }
}

}  // namespace minicol
