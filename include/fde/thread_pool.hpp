#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace fde {

// Rows handled by one parallel task. It is a multiple of 64 so that no two tasks ever write to the
// same bitmap word, and small enough (512 KB of doubles) to stay inside a typical L2 cache.
inline constexpr std::size_t kRowsPerTask = 65536;

// A fixed set of worker threads that share one queue.
class ThreadPool {
 public:
  // thread_count includes the calling thread, so ThreadPool(1) starts no workers and runs
  // everything inline. 0 means "use every hardware thread".
  explicit ThreadPool(std::size_t thread_count = 0);
  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  std::size_t thread_count() const { return workers_.size() + 1; }

  // Runs body(0) ... body(task_count - 1) and returns when all have finished.
  //
  // The calling thread works too instead of only waiting. That is what makes nested calls safe:
  // even if every worker is busy, the caller can always finish its own tasks, so it can never
  // deadlock.
  //
  // If tasks throw, the exception from the lowest task index is rethrown here.
  void parallel_for(std::size_t task_count, const std::function<void(std::size_t)>& body);

  // Splits [0, row_count) into pieces of rows_per_task and calls body(begin, end) for each.
  void parallel_rows(std::size_t row_count,
                     const std::function<void(std::size_t begin, std::size_t end)>& body,
                     std::size_t rows_per_task = kRowsPerTask);

 private:
  void worker_loop();

  std::vector<std::thread> workers_;
  std::queue<std::function<void()>> queue_;
  std::mutex mutex_;
  std::condition_variable work_available_;
  bool stopping_ = false;
};

inline std::size_t task_count_for(std::size_t rows, std::size_t rows_per_task = kRowsPerTask) {
  return (rows + rows_per_task - 1) / rows_per_task;
}

}  // namespace fde
