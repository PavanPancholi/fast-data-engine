#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "fde/key_map.hpp"
#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

// Three ways to find the rows holding a value. With n rows and m matches:
//
//                build          one lookup       also answers ranges
//   scan         nothing        O(n)             yes
//   SortedIndex  sort the rows  O(log n + m)     yes
//   HashIndex    O(n)           O(1 + m)         no
//
// The values to look up are given as text and converted to the column's type. Text that cannot be
// converted, such as "abc" for an integer column, simply matches nothing. Missing rows never match.
// Every method returns row numbers in ascending order.

std::vector<RowId> scan_for(const Column& column, std::string_view value);

class SortedIndex {
 public:
  SortedIndex(const Column& column, ThreadPool& pool);

  std::span<const RowId> find(std::string_view value) const;

  // Rows with low <= value <= high, ordered by value. Numeric columns only.
  std::span<const RowId> find_range(double low, double high) const;

 private:
  std::span<const RowId> rows_between(std::uint64_t low, std::uint64_t high) const;

  const Column& column_;
  std::vector<std::uint64_t> keys_;  // sorted
  std::vector<RowId> rows_;          // rows_[i] holds the value behind keys_[i]
  std::vector<StringDictionary::Code> ranks_;
};

class HashIndex {
 public:
  explicit HashIndex(const Column& column);

  std::span<const RowId> find(std::string_view value) const;

 private:
  const Column& column_;
  KeyMap groups_;                     // key -> group number
  std::vector<std::size_t> offsets_;  // group g is rows_[offsets_[g], offsets_[g + 1])
  std::vector<RowId> rows_;
};

}  // namespace fde
