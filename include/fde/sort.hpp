#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

enum class SortAlgorithm {
  Auto,      // std::stable_sort for small inputs, radix sort otherwise
  Standard,  // std::stable_sort, one thread: the baseline
  Merge,     // our merge sort, parallel:  O(n log n) comparisons
  Radix,     // our radix sort, parallel:  O(n * bytes that differ), no comparisons
};

SortAlgorithm parse_sort_algorithm(std::string_view name);

// What actually gets sorted: an order-preserving key (see order_key.hpp) and the row it came from.
struct KeyedRow {
  std::uint64_t key;
  RowId row;
};

// Sorts by key. All algorithms are stable: rows with equal keys keep their relative order.
void sort_keyed_rows(std::vector<KeyedRow>& rows, SortAlgorithm algorithm, ThreadPool& pool);

struct SortColumn {
  std::string name;
  bool descending = false;
};

// Row numbers in sorted order. Later columns break ties in earlier ones, and missing values come
// last in both directions.
std::vector<RowId> sorted_rows(const Table& table, std::span<const SortColumn> columns,
                               ThreadPool& pool, SortAlgorithm algorithm = SortAlgorithm::Auto);

}  // namespace fde
