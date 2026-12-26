#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "fde/moments.hpp"
#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

// Moments of all non-missing values. The result is bit-for-bit the same for any number of threads:
// rows are always cut at the same places and partial results are always merged in the same order.
Moments compute_moments(const Column& column, ThreadPool& pool);

// Exact quantiles by linear interpolation, like NumPy's default. `probabilities` must be ascending
// and between 0 and 1. The result is empty if every value is missing.
std::vector<double> compute_quantiles(const Column& column, std::span<const double> probabilities,
                                      ThreadPool& pool);

// One row per column: type, counts, mean, standard deviation, quartiles and so on.
Table describe(const Table& table, ThreadPool& pool);

// Pearson correlation of every pair of the given numeric columns, as a square table. Each pair uses
// the rows where both values are present.
Table correlation_matrix(const Table& table, std::span<const std::string> names, ThreadPool& pool);

}  // namespace fde
