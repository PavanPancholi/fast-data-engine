#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace fde {

// Count, sum, mean, variance and range of a stream of numbers, in constant memory.
//
// The textbook formula mean(x^2) - mean(x)^2 subtracts two nearly equal numbers and can lose every
// correct digit. Welford's method updates the mean and the sum of squared deviations directly and
// stays accurate. merge() combines two partial results (Chan et al.), which is what makes the
// calculation parallel.
struct Moments {
  std::uint64_t count = 0;
  double sum = 0;
  double mean = 0;
  double squared_deviations = 0;
  double min = std::numeric_limits<double>::infinity();
  double max = -std::numeric_limits<double>::infinity();

  void add(double value) {
    ++count;
    sum += value;
    const double delta = value - mean;
    mean += delta / static_cast<double>(count);
    squared_deviations += delta * (value - mean);
    min = std::min(min, value);
    max = std::max(max, value);
  }

  void merge(const Moments& other) {
    if (other.count == 0) return;
    if (count == 0) {
      *this = other;
      return;
    }
    const double a = static_cast<double>(count);
    const double b = static_cast<double>(other.count);
    const double delta = other.mean - mean;
    count += other.count;
    sum += other.sum;
    mean += delta * b / (a + b);
    squared_deviations += other.squared_deviations + delta * delta * a * b / (a + b);
    min = std::min(min, other.min);
    max = std::max(max, other.max);
  }

  // Sample variance (divides by n - 1). Undefined for fewer than two values.
  std::optional<double> variance() const {
    if (count < 2) return std::nullopt;
    return squared_deviations / static_cast<double>(count - 1);
  }
  std::optional<double> standard_deviation() const {
    const auto value = variance();
    if (!value) return std::nullopt;
    return std::sqrt(*value);
  }
};

}  // namespace fde
