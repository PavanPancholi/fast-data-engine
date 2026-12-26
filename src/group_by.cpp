// Grouping happens in two steps:
//
//   1. Give every row a group number 0, 1, 2, ... (assign_groups).
//   2. Update the statistics of each row's group (aggregate_column).
//
// Because group numbers are dense, step 2 indexes plain arrays instead of probing a hash table, and
// asking for more aggregates does not repeat the hashing.
//
// Both steps give every partition of rows its own private state and merge afterwards. Sharing one
// hash table between threads would need a lock for every row. The partitions depend only on the
// data, never on the thread count, so floating-point results do not change with --threads.

#include "fde/group_by.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <utility>

#include "fde/error.hpp"
#include "fde/key_map.hpp"
#include "fde/moments.hpp"
#include "fde/order_key.hpp"

namespace fde {
namespace {

using GroupId = KeyMap::Id;
constexpr std::size_t kMaxPartitions = 16;
constexpr std::uint64_t kMaxDirectKeys = 1 << 20;
constexpr std::uint64_t kAnyKey = std::numeric_limits<std::uint64_t>::max();

struct Groups {
  std::vector<GroupId> of_row;
  std::vector<RowId> first_row;  // an example row for each group
  std::size_t count() const { return first_row.size(); }
};

struct Partitions {
  std::size_t rows;
  std::size_t count;
  std::size_t start(std::size_t partition) const { return rows * partition / count; }
};

Partitions partition_rows(std::size_t rows, std::size_t min_rows_each) {
  return {rows, std::clamp<std::size_t>(rows / min_rows_each, 1, kMaxPartitions)};
}

// Numbers keys in order of first appearance and remembers where each first appeared.
//
// If all keys are known to be below a small limit, as dictionary codes are, a plain array indexed
// by the key replaces the hash table. Missing keys have no 64-bit value, so they are tracked
// separately.
class GroupNumbering {
 public:
  explicit GroupNumbering(std::uint64_t key_limit = kAnyKey)
      : use_array_(key_limit <= kMaxDirectKeys),
        group_of_key_(use_array_ ? static_cast<std::size_t>(key_limit) : 0, kUnassigned) {}

  GroupId number(std::optional<std::uint64_t> key, RowId row) {
    if (!key) return assign(missing_group_, row);
    if (use_array_) return assign(group_of_key_[*key], row);
    const KeyMap::Id key_id = map_.id_for(*key);
    if (key_id == group_of_key_.size()) group_of_key_.push_back(kUnassigned);
    return assign(group_of_key_[key_id], row);
  }
  std::vector<RowId>& first_row() { return first_row_; }

 private:
  static constexpr GroupId kUnassigned = std::numeric_limits<GroupId>::max();

  GroupId assign(GroupId& group, RowId row) {
    if (group == kUnassigned) {
      group = static_cast<GroupId>(first_row_.size());
      first_row_.push_back(row);
    }
    return group;
  }

  bool use_array_;
  KeyMap map_;
  std::vector<GroupId> group_of_key_;
  GroupId missing_group_ = kUnassigned;
  std::vector<RowId> first_row_;
};

// `key_of(row)` returns the row's key as an optional 64-bit value below `key_limit`.
template <typename KeyOf>
Groups number_rows(std::size_t rows, std::uint64_t key_limit, KeyOf key_of, ThreadPool& pool) {
  const Partitions partitions = partition_rows(rows, kRowsPerTask);
  Groups groups;
  groups.of_row.resize(rows);

  std::vector<GroupNumbering> local(partitions.count);
  pool.parallel_for(partitions.count, [&](std::size_t p) {
    // Work on a local object, so that threads do not write to neighbouring vector elements.
    GroupNumbering numbering(key_limit);
    for (std::size_t row = partitions.start(p); row < partitions.start(p + 1); ++row) {
      groups.of_row[row] = numbering.number(key_of(row), static_cast<RowId>(row));
    }
    local[p] = std::move(numbering);
  });

  // Merge only the distinct keys, which are usually far fewer than the rows. Going through the
  // partitions in order keeps the numbering in order of first appearance in the table.
  GroupNumbering merged(key_limit);
  std::vector<std::vector<GroupId>> translation(partitions.count);
  for (std::size_t p = 0; p < partitions.count; ++p) {
    for (const RowId row : local[p].first_row()) {
      translation[p].push_back(merged.number(key_of(row), row));
    }
  }
  pool.parallel_for(partitions.count, [&](std::size_t p) {
    for (std::size_t row = partitions.start(p); row < partitions.start(p + 1); ++row) {
      groups.of_row[row] = translation[p][groups.of_row[row]];
    }
  });
  groups.first_row = std::move(merged.first_row());
  return groups;
}

Groups group_by_column(const Column& column, ThreadPool& pool) {
  using Key = std::optional<std::uint64_t>;
  const auto number = [&](std::uint64_t key_limit, auto key_of_value) {
    return number_rows(
        column.size(), key_limit,
        [&](std::size_t row) { return column.is_null(row) ? Key{} : Key{key_of_value(row)}; },
        pool);
  };
  switch (column.type()) {
    case DataType::Int64:
      return number(kAnyKey, [v = column.ints()](std::size_t row) { return order_key(v[row]); });
    case DataType::Float64:
      return number(kAnyKey, [v = column.doubles()](std::size_t row) { return order_key(v[row]); });
    default:
      return number(column.dictionary().size(),
                    [v = column.codes()](std::size_t row) { return std::uint64_t{v[row]}; });
  }
}

// Several key columns are handled one at a time. The pair (group so far, group in the next column)
// is packed into one 64-bit key, like the row and column of a cell in a grid.
Groups assign_groups(const Table& table, std::span<const std::string> keys, ThreadPool& pool) {
  Groups groups = group_by_column(table.column(keys[0]), pool);
  for (const std::string& name : keys.subspan(1)) {
    const Groups next = group_by_column(table.column(name), pool);
    const std::uint64_t width = next.count();
    const std::uint64_t key_limit = groups.count() * width;
    groups = number_rows(
        table.row_count(), key_limit,
        [&](std::size_t row) {
          return std::optional<std::uint64_t>(groups.of_row[row] * width + next.of_row[row]);
        },
        pool);
  }
  return groups;
}

std::vector<Moments> aggregate_column(const Column& column, const Groups& groups,
                                      ThreadPool& pool) {
  // Every partition needs its own array with one entry per group. With many groups that would cost
  // more memory and merging than it saves, so use fewer partitions then.
  const Partitions partitions =
      partition_rows(column.size(), std::max(kRowsPerTask, groups.count() * 4));
  std::vector<std::vector<Moments>> partial(partitions.count);
  pool.parallel_for(partitions.count, [&](std::size_t p) {
    std::vector<Moments> local(groups.count());
    for (std::size_t row = partitions.start(p); row < partitions.start(p + 1); ++row) {
      if (!column.is_null(row)) local[groups.of_row[row]].add(column.number_at(row));
    }
    partial[p] = std::move(local);
  });
  for (std::size_t p = 1; p < partitions.count; ++p) {
    for (std::size_t group = 0; group < groups.count(); ++group) {
      partial[0][group].merge(partial[p][group]);
    }
  }
  return std::move(partial[0]);
}

Column count_rows(const Column* column, const Groups& groups) {
  std::vector<std::int64_t> counts(groups.count(), 0);
  for (std::size_t row = 0; row < groups.of_row.size(); ++row) {
    if (column == nullptr || !column->is_null(row)) ++counts[groups.of_row[row]];
  }
  return Column(std::move(counts));
}

std::optional<double> result_of(Aggregate::Function function, const Moments& moments) {
  if (function == Aggregate::Function::Sum) return moments.sum;  // the sum of nothing is zero
  if (moments.count == 0) return std::nullopt;
  switch (function) {
    case Aggregate::Function::Mean:
      return moments.mean;
    case Aggregate::Function::Min:
      return moments.min;
    case Aggregate::Function::Max:
      return moments.max;
    case Aggregate::Function::Std:
      return moments.standard_deviation();
    default:
      return moments.variance();
  }
}

constexpr std::pair<std::string_view, Aggregate::Function> kFunctionNames[] = {
    {"count", Aggregate::Function::Count}, {"sum", Aggregate::Function::Sum},
    {"mean", Aggregate::Function::Mean},   {"min", Aggregate::Function::Min},
    {"max", Aggregate::Function::Max},     {"std", Aggregate::Function::Std},
    {"var", Aggregate::Function::Var}};

std::string_view trim(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.remove_suffix(1);
  return text;
}

}  // namespace

std::string Aggregate::output_name() const {
  std::string name;
  for (const auto& [text, candidate] : kFunctionNames) {
    if (candidate == function) name = text;
  }
  return column.empty() ? name : name + "_" + column;
}

std::vector<Aggregate> parse_aggregates(std::string_view text) {
  std::vector<Aggregate> aggregates;
  std::string_view rest = trim(text);
  while (true) {
    const std::size_t open = rest.find('(');
    const std::size_t close = rest.find(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
      throw Error("cannot read aggregates '" + std::string(text) +
                  "'; write them like \"count(), mean(expression)\"");
    }
    const std::string_view name = trim(rest.substr(0, open));
    const std::string column(trim(rest.substr(open + 1, close - open - 1)));
    const auto* found = std::find_if(std::begin(kFunctionNames), std::end(kFunctionNames),
                                     [&](const auto& entry) { return entry.first == name; });
    if (found == std::end(kFunctionNames)) {
      throw Error("unknown aggregate '" + std::string(name) +
                  "' (available: count, sum, mean, min, max, std, var)");
    }
    if (column.empty() && found->second != Aggregate::Function::Count) {
      throw Error("aggregate '" + std::string(name) + "' needs a column, for example " +
                  std::string(name) + "(expression)");
    }
    aggregates.push_back({found->second, column});

    rest = trim(rest.substr(close + 1));
    if (rest.empty()) return aggregates;
    if (rest.front() != ',')
      throw Error("expected ',' between aggregates in '" + std::string(text) + "'");
    rest.remove_prefix(1);
  }
}

Table group_by(const Table& table, std::span<const std::string> keys,
               std::span<const Aggregate> aggregates, ThreadPool& pool) {
  if (keys.empty()) throw Error("group by needs at least one column");
  for (const Aggregate& aggregate : aggregates) {
    if (aggregate.function != Aggregate::Function::Count &&
        !table.column(aggregate.column).is_numeric()) {
      throw Error("cannot compute " + aggregate.output_name() + ": column '" + aggregate.column +
                  "' is text");
    }
  }

  const Groups groups = assign_groups(table, keys, pool);
  Table out = table.select(keys).take(groups.first_row, pool);

  std::map<std::string, std::vector<Moments>> moments;  // computed once per value column
  for (const Aggregate& aggregate : aggregates) {
    if (aggregate.function == Aggregate::Function::Count) {
      const Column* column = aggregate.column.empty() ? nullptr : &table.column(aggregate.column);
      out.add_column(aggregate.output_name(), count_rows(column, groups));
      continue;
    }
    auto [entry, is_new] = moments.try_emplace(aggregate.column);
    if (is_new) entry->second = aggregate_column(table.column(aggregate.column), groups, pool);

    std::vector<double> values(groups.count());
    Bitmap nulls(groups.count());
    for (std::size_t group = 0; group < groups.count(); ++group) {
      const auto value = result_of(aggregate.function, entry->second[group]);
      if (value && !std::isnan(*value)) {
        values[group] = *value;
      } else {
        nulls.set(group);
      }
    }
    out.add_column(aggregate.output_name(), Column(std::move(values), std::move(nulls)));
  }
  return out;
}

}  // namespace fde
