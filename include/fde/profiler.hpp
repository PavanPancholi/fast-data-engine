#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

namespace fde {

// Records how long each step of a command took.
class Profiler {
 public:
  struct Stage {
    std::string name;
    double seconds = 0;
    std::size_t rows = 0;   // rows produced by the step
    std::size_t bytes = 0;  // input bytes, when the step reads a file
  };

  // Runs `work` and records its duration. `work` returns the number of rows it produced.
  template <typename Work>
  void measure(std::string name, Work work, std::size_t bytes = 0) {
    const auto start = std::chrono::steady_clock::now();
    const std::size_t rows = work();
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    stages_.push_back({std::move(name), elapsed.count(), rows, bytes});
  }

  const std::vector<Stage>& stages() const { return stages_; }

  std::string to_text(std::size_t threads) const;
  std::string to_json(const std::string& command, std::size_t threads) const;

 private:
  double total_seconds() const;
  std::vector<Stage> stages_;
};

// The most physical memory the process has used so far.
std::size_t peak_memory_bytes();

}  // namespace fde
