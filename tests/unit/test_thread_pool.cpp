#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>

#include "minicol/concurrency/thread_pool.hpp"

using namespace minicol;

TEST(ThreadPool, RunsTasksAndReturnsResults) {
  ThreadPool pool(4);
  std::vector<std::future<int>> fs;
  for (int i = 0; i < 100; ++i) fs.push_back(pool.submit([i] { return i * i; }));
  long total = 0;
  for (auto& f : fs) total += f.get();
  EXPECT_EQ(total, 328350);  // sum of squares 0..99
}

TEST(ThreadPool, VoidTasksAndMoveOnlyCaptures) {
  ThreadPool pool(2);
  std::atomic<int> n{0};
  auto p = std::make_unique<int>(7);
  auto f = pool.submit([&n, p = std::move(p)] { n += *p; });
  f.get();
  EXPECT_EQ(n.load(), 7);
}

TEST(ThreadPool, ExceptionsPropagateThroughFutures) {
  ThreadPool pool(2);
  auto bad = pool.submit([]() -> int { throw std::runtime_error("boom"); });
  auto good = pool.submit([] { return 5; });
  EXPECT_THROW(bad.get(), std::runtime_error);
  EXPECT_EQ(good.get(), 5);  // the pool survives a throwing task
  EXPECT_EQ(pool.submit([] { return 6; }).get(), 6);
}

TEST(ThreadPool, UsesMultipleWorkerThreads) {
  ThreadPool pool(4);
  std::mutex m;
  std::set<std::thread::id> ids;
  std::atomic<int> arrived{0};
  std::vector<std::future<void>> fs;
  for (int i = 0; i < 4; ++i) {
    fs.push_back(pool.submit([&] {
      {
        std::lock_guard<std::mutex> l(m);
        ids.insert(std::this_thread::get_id());
      }
      ++arrived;
      // Wait until all four tasks are running at once: only possible with 4 real workers.
      auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (arrived.load() < 4 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    }));
  }
  for (auto& f : fs) f.get();
  EXPECT_EQ(ids.size(), 4u);
}

TEST(ThreadPool, ShutdownDrainsQueuedWork) {
  std::atomic<int> done{0};
  {
    ThreadPool pool(2);
    for (int i = 0; i < 200; ++i) {
      pool.submit([&] {
        std::this_thread::sleep_for(std::chrono::microseconds(50));
        ++done;
      });
    }
    // destructor -> shutdown(): must finish all 200 queued tasks
  }
  EXPECT_EQ(done.load(), 200);
}

TEST(ThreadPool, ShutdownIsIdempotentAndRejectsNewWork) {
  ThreadPool pool(2);
  pool.shutdown();
  pool.shutdown();
  EXPECT_THROW(pool.submit([] { return 1; }), ExecutionError);
}

TEST(ThreadPool, ZeroWorkersRejected) {
  EXPECT_THROW(ThreadPool(0), std::invalid_argument);
}

TEST(ThreadPool, IdleWorkersWakeForLaterTasks) {
  ThreadPool pool(3);
  std::this_thread::sleep_for(std::chrono::milliseconds(30));  // workers are all waiting
  EXPECT_EQ(pool.submit([] { return 42; }).get(), 42);
}

TEST(ThreadPool, StressManySmallTasksFromManyProducers) {
  ThreadPool pool(4);
  std::atomic<long> sum{0};
  std::vector<std::thread> producers;
  std::vector<std::vector<std::future<void>>> all(4);
  for (int p = 0; p < 4; ++p) {
    producers.emplace_back([&, p] {
      for (int i = 1; i <= 2000; ++i)
        all[static_cast<size_t>(p)].push_back(pool.submit([&sum, i] { sum += i; }));
    });
  }
  for (auto& t : producers) t.join();
  for (auto& v : all) {
    for (auto& f : v) f.get();
  }
  EXPECT_EQ(sum.load(), 4L * 2000 * 2001 / 2);
}

TEST(ThreadPool, RepeatedCreateDestroy) {
  for (int i = 0; i < 50; ++i) {
    ThreadPool pool(3);
    EXPECT_EQ(pool.submit([i] { return i; }).get(), i);
  }
}
