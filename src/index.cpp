#include "fde/index.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "fde/error.hpp"
#include "fde/number_format.hpp"
#include "fde/order_key.hpp"
#include "fde/sort.hpp"

namespace fde {
namespace {

// The key a row would have if it held `value`, or nothing if no row can. For text the key is the
// dictionary code.
std::optional<std::uint64_t> key_of(const Column& column, std::string_view value) {
  switch (column.type()) {
    case DataType::Int64:
      if (const auto number = parse_int64(value)) return order_key(*number);
      return std::nullopt;
    case DataType::Float64:
      if (const auto number = parse_double(value)) return order_key(*number);
      return std::nullopt;
    default:
      if (const auto code = column.dictionary().find(value)) return *code;
      return std::nullopt;
  }
}

std::uint64_t key_at(const Column& column, std::size_t row) {
  switch (column.type()) {
    case DataType::Int64:
      return order_key(column.ints()[row]);
    case DataType::Float64:
      return order_key(column.doubles()[row]);
    default:
      return column.codes()[row];
  }
}

}  // namespace

std::vector<RowId> scan_for(const Column& column, std::string_view value) {
  std::vector<RowId> found;
  const auto key = key_of(column, value);
  if (!key) return found;
  for (std::size_t row = 0; row < column.size(); ++row) {
    if (key_at(column, row) == *key && !column.is_null(row))
      found.push_back(static_cast<RowId>(row));
  }
  return found;
}

SortedIndex::SortedIndex(const Column& column, ThreadPool& pool) : column_(column) {
  if (column.type() == DataType::String) ranks_ = column.dictionary().ranks();
  const OrderKeys order_keys(column);
  std::vector<KeyedRow> entries;
  entries.reserve(column.size() - column.null_count());
  for (std::size_t row = 0; row < column.size(); ++row) {
    if (!column.is_null(row)) entries.push_back({order_keys[row], static_cast<RowId>(row)});
  }
  sort_keyed_rows(entries, SortAlgorithm::Auto, pool);

  // Keys and rows are stored apart, so a binary search only loads keys into the cache.
  keys_.reserve(entries.size());
  rows_.reserve(entries.size());
  for (const KeyedRow& entry : entries) {
    keys_.push_back(entry.key);
    rows_.push_back(entry.row);
  }
}

std::span<const RowId> SortedIndex::rows_between(std::uint64_t low, std::uint64_t high) const {
  if (low > high) return {};
  const auto first = std::lower_bound(keys_.begin(), keys_.end(), low);
  const auto last = std::upper_bound(first, keys_.end(), high);
  return std::span(rows_).subspan(static_cast<std::size_t>(first - keys_.begin()),
                                  static_cast<std::size_t>(last - first));
}

std::span<const RowId> SortedIndex::find(std::string_view value) const {
  const auto key = key_of(column_, value);
  if (!key) return {};
  const std::uint64_t order = column_.type() == DataType::String ? ranks_[*key] : *key;
  return rows_between(order, order);
}

std::span<const RowId> SortedIndex::find_range(double low, double high) const {
  if (column_.type() == DataType::Float64) return rows_between(order_key(low), order_key(high));
  if (column_.type() == DataType::String) throw Error("range search needs a numeric column");

  // Round inwards to whole numbers, and stay inside what a 64-bit integer can hold.
  constexpr double kLimit = 9223372036854775808.0;  // 2^63
  low = std::ceil(low);
  high = std::floor(high);
  if (!(low < kLimit) || !(high >= -kLimit)) return {};
  const std::int64_t first = low <= -kLimit ? INT64_MIN : static_cast<std::int64_t>(low);
  const std::int64_t last = high >= kLimit ? INT64_MAX : static_cast<std::int64_t>(high);
  return rows_between(order_key(first), order_key(last));
}

HashIndex::HashIndex(const Column& column) : column_(column) {
  // First pass: number the distinct values and count the rows of each.
  std::vector<KeyMap::Id> group_of(column.size());
  std::vector<std::size_t> counts;
  for (std::size_t row = 0; row < column.size(); ++row) {
    if (column.is_null(row)) continue;
    const KeyMap::Id group = groups_.id_for(key_at(column, row));
    if (group == counts.size()) counts.push_back(0);
    ++counts[group];
    group_of[row] = group;
  }
  offsets_.assign(counts.size() + 1, 0);
  for (std::size_t group = 0; group < counts.size(); ++group) {
    offsets_[group + 1] = offsets_[group] + counts[group];
  }
  // Second pass: put each row into its group's range. One array holds all groups, instead of a
  // separate vector per distinct value.
  rows_.resize(offsets_.back());
  std::vector<std::size_t> next(offsets_.begin(), offsets_.end() - 1);
  for (std::size_t row = 0; row < column.size(); ++row) {
    if (!column.is_null(row)) rows_[next[group_of[row]]++] = static_cast<RowId>(row);
  }
}

std::span<const RowId> HashIndex::find(std::string_view value) const {
  const auto key = key_of(column_, value);
  if (!key) return {};
  const auto group = groups_.find(*key);
  if (!group) return {};
  return std::span(rows_).subspan(offsets_[*group], offsets_[*group + 1] - offsets_[*group]);
}

}  // namespace fde
