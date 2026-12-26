#include "fde/thread_pool.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <limits>
#include <memory>
#include <utility>

namespace fde {
namespace {

// State shared by everyone working on one parallel_for call. Workers hold it through a shared_ptr,
// because a worker may pick up its queue entry only after the call has already returned.
struct Batch {
  explicit Batch(std::size_t count, const std::function<void(std::size_t)>& fn)
      : task_count(count), body(&fn) {}

  const std::size_t task_count;
  // Only dereferenced after claiming a task, which is impossible once parallel_for has returned.
  const std::function<void(std::size_t)>* body;

  std::atomic<std::size_t> next_task{0};
  // Tasks after a failed one are skipped, but earlier ones still run. That way the error reported
  // is always the first one in task order, no matter how the threads were scheduled.
  std::atomic<std::size_t> first_failed_task{std::numeric_limits<std::size_t>::max()};

  std::mutex mutex;
  std::condition_variable all_done;
  std::size_t finished = 0;
  std::exception_ptr failure;

  // Claims tasks one at a time until none are left. Because tasks are claimed dynamically, a thread
  // that gets slow tasks simply claims fewer of them.
  void work() {
    while (true) {
      const std::size_t task = next_task.fetch_add(1, std::memory_order_relaxed);
      if (task >= task_count) return;
      std::exception_ptr error;
      if (task < first_failed_task.load(std::memory_order_relaxed)) {
        try {
          (*body)(task);
        } catch (...) {
          error = std::current_exception();
        }
      }
      const std::lock_guard lock(mutex);
      if (error && task < first_failed_task.load(std::memory_order_relaxed)) {
        failure = std::move(error);
        first_failed_task.store(task, std::memory_order_relaxed);
      }
      if (++finished == task_count) all_done.notify_all();
    }
  }
};

}  // namespace

ThreadPool::ThreadPool(std::size_t thread_count) {
  if (thread_count == 0) thread_count = std::max(1U, std::thread::hardware_concurrency());
  workers_.reserve(thread_count - 1);
  for (std::size_t i = 1; i < thread_count; ++i) workers_.emplace_back([this] { worker_loop(); });
}

ThreadPool::~ThreadPool() {
  {
    const std::lock_guard lock(mutex_);
    stopping_ = true;
  }
  work_available_.notify_all();
  for (std::thread& worker : workers_) worker.join();
}

void ThreadPool::worker_loop() {
  while (true) {
    std::function<void()> job;
    {
      std::unique_lock lock(mutex_);
      work_available_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) return;  // stopping, and nothing left to do
      job = std::move(queue_.front());
      queue_.pop();
    }
    job();
  }
}

void ThreadPool::parallel_for(std::size_t task_count,
                              const std::function<void(std::size_t)>& body) {
  if (task_count == 0) return;
  const std::size_t helpers = std::min(workers_.size(), task_count - 1);
  if (helpers == 0) {
    for (std::size_t task = 0; task < task_count; ++task) body(task);
    return;
  }

  const auto batch = std::make_shared<Batch>(task_count, body);
  {
    const std::lock_guard lock(mutex_);
    for (std::size_t i = 0; i < helpers; ++i) queue_.emplace([batch] { batch->work(); });
  }
  work_available_.notify_all();
  batch->work();

  std::unique_lock lock(batch->mutex);
  batch->all_done.wait(lock, [&] { return batch->finished == batch->task_count; });
  // Take the exception out of the shared state, so that a worker that is slow to let go of the
  // batch is not the one to destroy it while our caller is still reading the message.
  if (batch->failure) std::rethrow_exception(std::exchange(batch->failure, nullptr));
}

void ThreadPool::parallel_rows(std::size_t row_count,
                               const std::function<void(std::size_t, std::size_t)>& body,
                               std::size_t rows_per_task) {
  parallel_for(task_count_for(row_count, rows_per_task), [&](std::size_t task) {
    const std::size_t begin = task * rows_per_task;
    body(begin, std::min(begin + rows_per_task, row_count));
  });
}

}  // namespace fde
