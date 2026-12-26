#include "fde/sort.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <utility>

#include "fde/error.hpp"
#include "fde/order_key.hpp"

namespace fde {
namespace {

constexpr std::size_t kInsertionSortSize = 32;
constexpr std::size_t kSmallInput = 4096;

bool key_less(const KeyedRow& a, const KeyedRow& b) { return a.key < b.key; }

// ---------------------------------------------------------------------------------------------
// Merge sort

void insertion_sort(std::span<KeyedRow> rows) {
  for (std::size_t i = 1; i < rows.size(); ++i) {
    const KeyedRow current = rows[i];
    std::size_t j = i;
    for (; j > 0 && current.key < rows[j - 1].key; --j) rows[j] = rows[j - 1];
    rows[j] = current;
  }
}

// Merges two sorted ranges. On equal keys the left one goes first, which keeps the sort stable.
void merge_ranges(std::span<const KeyedRow> left, std::span<const KeyedRow> right, KeyedRow* out) {
  std::size_t i = 0;
  std::size_t j = 0;
  while (i < left.size() && j < right.size()) {
    *out++ = right[j].key < left[i].key ? right[j++] : left[i++];
  }
  out = std::copy(left.begin() + static_cast<std::ptrdiff_t>(i), left.end(), out);
  std::copy(right.begin() + static_cast<std::ptrdiff_t>(j), right.end(), out);
}

// Bottom-up merge sort on one thread: sort tiny runs in place, then keep merging pairs of runs
// while swapping the roles of the two buffers. The result always ends up in `rows`.
void merge_sort_serial(std::span<KeyedRow> rows, std::span<KeyedRow> buffer) {
  const std::size_t n = rows.size();
  for (std::size_t begin = 0; begin < n; begin += kInsertionSortSize) {
    insertion_sort(rows.subspan(begin, std::min(kInsertionSortSize, n - begin)));
  }
  std::span<KeyedRow> from = rows;
  std::span<KeyedRow> to = buffer;
  for (std::size_t width = kInsertionSortSize; width < n; width *= 2) {
    for (std::size_t begin = 0; begin < n; begin += 2 * width) {
      const std::size_t middle = std::min(begin + width, n);
      const std::size_t end = std::min(begin + 2 * width, n);
      merge_ranges(from.subspan(begin, middle - begin), from.subspan(middle, end - middle),
                   to.data() + begin);
    }
    std::swap(from, to);
  }
  if (from.data() != rows.data()) std::copy(from.begin(), from.end(), rows.begin());
}

// How many of the first `count` merged elements come from `left`? Found by binary search. This lets
// several threads work on one merge: each can compute where its share of the output begins in both
// inputs. The technique is known as "merge path".
std::size_t split_merge(std::span<const KeyedRow> left, std::span<const KeyedRow> right,
                        std::size_t count) {
  std::size_t low = count > right.size() ? count - right.size() : 0;
  std::size_t high = std::min(count, left.size());
  while (low < high) {
    const std::size_t from_left = low + (high - low) / 2;
    const std::size_t from_right = count - from_left;
    if (left[from_left].key <= right[from_right - 1].key) {
      low = from_left + 1;  // left[from_left] comes before something already included: take more
    } else {
      high = from_left;
    }
  }
  return low;
}

void merge_sort_parallel(std::vector<KeyedRow>& rows, ThreadPool& pool) {
  const std::size_t n = rows.size();
  std::vector<KeyedRow> buffer(n);
  std::size_t run_count = 1;
  while (run_count < pool.thread_count() && n / (run_count * 2) >= kSmallInput) run_count *= 2;
  const auto run_start = [&](std::size_t run) { return n * run / run_count; };

  pool.parallel_for(run_count, [&](std::size_t run) {
    const std::size_t begin = run_start(run);
    const std::size_t length = run_start(run + 1) - begin;
    merge_sort_serial(std::span(rows).subspan(begin, length),
                      std::span(buffer).subspan(begin, length));
  });

  // Each round merges neighbouring groups of runs. Every merge is cut into equal shares of output
  // so that all threads stay busy, even in the last round where only a single merge is left.
  std::span<KeyedRow> from = rows;
  std::span<KeyedRow> to = buffer;
  for (std::size_t width = 1; width < run_count; width *= 2) {
    const std::size_t merges = run_count / (2 * width);
    const std::size_t shares = run_count / merges;
    pool.parallel_for(merges * shares, [&](std::size_t task) {
      const std::size_t first_run = task / shares * 2 * width;
      const std::size_t share = task % shares;
      const std::size_t begin = run_start(first_run);
      const std::size_t middle = run_start(first_run + width);
      const std::size_t end = run_start(first_run + 2 * width);
      const std::span<const KeyedRow> left = from.subspan(begin, middle - begin);
      const std::span<const KeyedRow> right = from.subspan(middle, end - middle);

      const std::size_t out_begin = (end - begin) * share / shares;
      const std::size_t out_end = (end - begin) * (share + 1) / shares;
      const std::size_t left_begin = split_merge(left, right, out_begin);
      const std::size_t left_end = split_merge(left, right, out_end);
      const std::size_t right_begin = out_begin - left_begin;
      const std::size_t right_end = out_end - left_end;
      merge_ranges(left.subspan(left_begin, left_end - left_begin),
                   right.subspan(right_begin, right_end - right_begin),
                   to.data() + begin + out_begin);
    });
    std::swap(from, to);
  }
  if (from.data() != rows.data()) rows.swap(buffer);
}

// ---------------------------------------------------------------------------------------------
// Radix sort

// Least-significant-digit radix sort, one byte per pass. Each pass is a stable counting sort: count
// how often each byte value occurs, turn the counts into starting positions, move the rows there.
//
// To run a pass in parallel, the input is cut into blocks. Block b's rows with byte value v go
// right after those of blocks 0..b-1 with the same value, so every block knows its own destinations
// up front and no two threads ever write to the same place.
void radix_sort_parallel(std::vector<KeyedRow>& rows, ThreadPool& pool) {
  constexpr std::size_t kValues = 256;
  using Counts = std::array<std::size_t, kValues>;
  const std::size_t n = rows.size();
  const std::size_t blocks = std::clamp<std::size_t>(n / kRowsPerTask, 1, pool.thread_count());
  const auto block_start = [&](std::size_t block) { return n * block / blocks; };

  // Bytes that are the same in every key cannot affect the order. Small integers and dictionary
  // ranks differ in only one to three bytes, which skips most of the eight passes.
  std::vector<std::uint64_t> differing(blocks, 0);
  pool.parallel_for(blocks, [&](std::size_t block) {
    std::uint64_t bits = 0;
    for (std::size_t i = block_start(block); i < block_start(block + 1); ++i) {
      bits |= rows[i].key ^ rows[0].key;
    }
    differing[block] = bits;
  });
  std::uint64_t differing_bits = 0;
  for (const std::uint64_t bits : differing) differing_bits |= bits;

  std::vector<KeyedRow> buffer(n);
  std::vector<Counts> positions(blocks);
  for (unsigned shift = 0; shift < 64; shift += 8) {
    if (((differing_bits >> shift) & 0xFF) == 0) continue;

    pool.parallel_for(blocks, [&](std::size_t block) {
      Counts counts{};
      for (std::size_t i = block_start(block); i < block_start(block + 1); ++i) {
        ++counts[(rows[i].key >> shift) & 0xFF];
      }
      positions[block] = counts;
    });

    std::size_t next = 0;
    for (std::size_t value = 0; value < kValues; ++value) {
      for (Counts& counts : positions) next += std::exchange(counts[value], next);
    }

    pool.parallel_for(blocks, [&](std::size_t block) {
      Counts destination = positions[block];
      for (std::size_t i = block_start(block); i < block_start(block + 1); ++i) {
        buffer[destination[(rows[i].key >> shift) & 0xFF]++] = rows[i];
      }
    });
    rows.swap(buffer);
  }
}

}  // namespace

SortAlgorithm parse_sort_algorithm(std::string_view name) {
  if (name == "auto") return SortAlgorithm::Auto;
  if (name == "std") return SortAlgorithm::Standard;
  if (name == "merge") return SortAlgorithm::Merge;
  if (name == "radix") return SortAlgorithm::Radix;
  throw Error("unknown sort algorithm '" + std::string(name) +
              "' (expected auto, std, merge or radix)");
}

void sort_keyed_rows(std::vector<KeyedRow>& rows, SortAlgorithm algorithm, ThreadPool& pool) {
  if (rows.size() < 2) return;
  if (algorithm == SortAlgorithm::Auto) {
    algorithm = rows.size() < kSmallInput ? SortAlgorithm::Standard : SortAlgorithm::Radix;
  }
  switch (algorithm) {
    case SortAlgorithm::Merge:
      merge_sort_parallel(rows, pool);
      break;
    case SortAlgorithm::Radix:
      radix_sort_parallel(rows, pool);
      break;
    default:
      std::stable_sort(rows.begin(), rows.end(), key_less);
  }
}

std::vector<RowId> sorted_rows(const Table& table, std::span<const SortColumn> columns,
                               ThreadPool& pool, SortAlgorithm algorithm) {
  std::vector<RowId> order(table.row_count());
  std::iota(order.begin(), order.end(), RowId{0});

  // Sort by the least important column first. Because every sort is stable, ties in a later sort
  // keep the order established by the earlier ones.
  for (auto sort_column = columns.rbegin(); sort_column != columns.rend(); ++sort_column) {
    const Column& column = table.column(sort_column->name);

    std::vector<RowId> missing;
    if (column.has_nulls()) {
      const auto first_missing = std::stable_partition(
          order.begin(), order.end(), [&](RowId row) { return !column.is_null(row); });
      missing.assign(first_missing, order.end());
      order.erase(first_missing, order.end());
    }

    const OrderKeys keys(column);
    const std::uint64_t flip = sort_column->descending ? ~std::uint64_t{0} : 0;
    std::vector<KeyedRow> rows(order.size());
    pool.parallel_rows(rows.size(), [&](std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i) rows[i] = {keys[order[i]] ^ flip, order[i]};
    });
    sort_keyed_rows(rows, algorithm, pool);
    pool.parallel_rows(rows.size(), [&](std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i) order[i] = rows[i].row;
    });
    order.insert(order.end(), missing.begin(), missing.end());
  }
  return order;
}

}  // namespace fde
