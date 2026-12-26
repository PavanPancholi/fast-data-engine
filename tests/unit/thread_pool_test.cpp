#include "fde/thread_pool.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <stdexcept>
#include <string>
#include <vector>

namespace fde {
namespace {

TEST(ThreadPool, RunsEveryTaskExactlyOnce) {
  for (const std::size_t threads : {1, 2, 8}) {
    ThreadPool pool(threads);
    EXPECT_EQ(pool.thread_count(), threads);
    std::vector<std::atomic<int>> runs(1000);
    pool.parallel_for(runs.size(), [&](std::size_t i) { ++runs[i]; });
    for (const auto& count : runs) EXPECT_EQ(count.load(), 1);
  }
}

TEST(ThreadPool, ZeroTasksIsFine) {
  ThreadPool pool(4);
  pool.parallel_for(0, [](std::size_t) { FAIL(); });
}

TEST(ThreadPool, NestedCallsDoNotDeadlock) {
  ThreadPool pool(4);
  std::atomic<int> total{0};
  pool.parallel_for(16, [&](std::size_t) {
    pool.parallel_for(16,
                      [&](std::size_t) { pool.parallel_for(4, [&](std::size_t) { ++total; }); });
  });
  EXPECT_EQ(total.load(), 16 * 16 * 4);
}

TEST(ThreadPool, ReportsTheFirstErrorInTaskOrder) {
  ThreadPool pool(4);
  for (int repeat = 0; repeat < 200; ++repeat) {
    try {
      pool.parallel_for(64, [](std::size_t i) {
        if (i >= 5) throw std::runtime_error(std::to_string(i));
      });
      FAIL();
    } catch (const std::runtime_error& error) {
      EXPECT_STREQ(error.what(), "5");
    }
  }
}

TEST(ThreadPool, StaysUsableAfterAnError) {
  ThreadPool pool(4);
  EXPECT_THROW(pool.parallel_for(8, [](std::size_t) { throw std::runtime_error("x"); }),
               std::runtime_error);
  std::atomic<int> runs{0};
  pool.parallel_for(8, [&](std::size_t) { ++runs; });
  EXPECT_EQ(runs.load(), 8);
}

TEST(ThreadPool, ManyShortBatches) {
  // Workers often wake up only after the caller has finished everything. This checks that such late
  // workers never touch data that no longer exists (run it with a sanitizer).
  ThreadPool pool(8);
  for (int repeat = 0; repeat < 5000; ++repeat) {
    std::atomic<int> runs{0};
    pool.parallel_for(3, [&](std::size_t) { ++runs; });
    ASSERT_EQ(runs.load(), 3);
  }
}

TEST(ThreadPool, ParallelRowsCoversTheRangeWithoutOverlap) {
  ThreadPool pool(4);
  std::vector<std::atomic<int>> visits(1000);
  pool.parallel_rows(
      visits.size(),
      [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) ++visits[i];
      },
      64);
  for (const auto& count : visits) EXPECT_EQ(count.load(), 1);
}

}  // namespace
}  // namespace fde
