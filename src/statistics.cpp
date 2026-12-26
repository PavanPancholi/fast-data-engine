#include "fde/statistics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "fde/error.hpp"

namespace fde {
namespace {

// Moments of one block of rows. The rows are visited twice: once for the mean and once for the
// deviations from it. That is faster than Welford's update, which needs a division per value, and
// the block is still in the cache for the second visit.
Moments block_moments(const Column& column, std::size_t begin, std::size_t end) {
  Moments result;
  for (std::size_t row = begin; row < end; ++row) {
    if (column.is_null(row)) continue;
    const double value = column.number_at(row);
    ++result.count;
    result.sum += value;
    result.min = std::min(result.min, value);
    result.max = std::max(result.max, value);
  }
  if (result.count == 0) return result;
  result.mean = result.sum / static_cast<double>(result.count);
  for (std::size_t row = begin; row < end; ++row) {
    if (column.is_null(row)) continue;
    const double deviation = column.number_at(row) - result.mean;
    result.squared_deviations += deviation * deviation;
  }
  return result;
}

std::size_t distinct_strings(const Column& column) {
  // A filtered column may share a dictionary with entries it no longer uses, so count codes.
  std::vector<bool> used(column.dictionary().size(), false);
  for (std::size_t row = 0; row < column.size(); ++row) {
    if (!column.is_null(row)) used[column.codes()[row]] = true;
  }
  return static_cast<std::size_t>(std::count(used.begin(), used.end(), true));
}

// Builds a float column in which some cells may be missing.
class OptionalColumnBuilder {
 public:
  void append(std::optional<double> value) {
    const bool present = value.has_value() && !std::isnan(*value);
    values_.push_back(present ? *value : 0.0);
    nulls_.push_back(!present);
  }
  Column finish() { return Column(std::move(values_), std::move(nulls_)); }

 private:
  std::vector<double> values_;
  Bitmap nulls_;
};

}  // namespace

Moments compute_moments(const Column& column, ThreadPool& pool) {
  if (!column.is_numeric()) throw Error("statistics need a numeric column");
  std::vector<Moments> partial(task_count_for(column.size()));
  pool.parallel_rows(column.size(), [&](std::size_t begin, std::size_t end) {
    partial[begin / kRowsPerTask] = block_moments(column, begin, end);
  });
  Moments total;
  for (const Moments& block : partial) total.merge(block);
  return total;
}

std::vector<double> compute_quantiles(const Column& column, std::span<const double> probabilities,
                                      ThreadPool& pool) {
  std::vector<double> values(column.size());
  pool.parallel_rows(column.size(), [&](std::size_t begin, std::size_t end) {
    for (std::size_t row = begin; row < end; ++row) values[row] = column.number_at(row);
  });
  if (column.has_nulls()) {
    std::size_t kept = 0;
    for (std::size_t row = 0; row < values.size(); ++row) {
      if (!column.is_null(row)) values[kept++] = values[row];
    }
    values.resize(kept);
  }
  if (values.empty()) return {};

  // A full sort is not needed. nth_element puts one element in its sorted place in linear time,
  // with smaller ones before it, so the next, larger quantile only has to look at what comes after.
  std::vector<double> result;
  auto unsorted_begin = values.begin();
  for (const double probability : probabilities) {
    const double position = probability * static_cast<double>(values.size() - 1);
    const auto below = values.begin() + static_cast<std::ptrdiff_t>(position);
    std::nth_element(unsorted_begin, below, values.end());
    unsorted_begin = below;
    const double fraction = position - std::floor(position);
    double quantile = *below;
    if (fraction > 0) {
      const double above = *std::min_element(below + 1, values.end());
      if (above != quantile) quantile += fraction * (above - quantile);
    }
    result.push_back(quantile);
  }
  return result;
}

Table describe(const Table& table, ThreadPool& pool) {
  constexpr std::array kQuartiles{0.25, 0.5, 0.75};
  struct Summary {
    Moments moments;
    std::vector<double> quartiles;
    std::size_t distinct = 0;
  };
  std::vector<Summary> summaries(table.column_count());
  pool.parallel_for(table.column_count(), [&](std::size_t i) {
    const Column& column = table.column(i);
    if (column.is_numeric()) {
      summaries[i].moments = compute_moments(column, pool);
      summaries[i].quartiles = compute_quantiles(column, kQuartiles, pool);
    } else {
      summaries[i].distinct = distinct_strings(column);
    }
  });

  auto names = std::make_shared<StringDictionary>();
  auto types = std::make_shared<StringDictionary>();
  std::vector<StringDictionary::Code> name_codes;
  std::vector<StringDictionary::Code> type_codes;
  std::vector<std::int64_t> counts;
  std::vector<std::int64_t> missing;
  OptionalColumnBuilder distinct, mean, deviation, min, q25, median, q75, max;
  for (std::size_t i = 0; i < table.column_count(); ++i) {
    const Column& column = table.column(i);
    const auto& [moments, quartiles, distinct_count] = summaries[i];
    name_codes.push_back(names->intern(table.name(i)));
    type_codes.push_back(types->intern(type_name(column.type())));
    counts.push_back(static_cast<std::int64_t>(column.size() - column.null_count()));
    missing.push_back(static_cast<std::int64_t>(column.null_count()));

    const bool numeric = moments.count > 0;
    const auto if_numeric = [&](double value) {
      return numeric ? std::optional<double>(value) : std::nullopt;
    };
    distinct.append(column.is_numeric()
                        ? std::nullopt
                        : std::optional<double>(static_cast<double>(distinct_count)));
    mean.append(if_numeric(moments.mean));
    deviation.append(moments.standard_deviation());
    min.append(if_numeric(moments.min));
    q25.append(numeric ? std::optional<double>(quartiles[0]) : std::nullopt);
    median.append(numeric ? std::optional<double>(quartiles[1]) : std::nullopt);
    q75.append(numeric ? std::optional<double>(quartiles[2]) : std::nullopt);
    max.append(if_numeric(moments.max));
  }

  Table out;
  out.add_column("column", Column(StringValues{std::move(name_codes), std::move(names)}));
  out.add_column("type", Column(StringValues{std::move(type_codes), std::move(types)}));
  out.add_column("count", Column(std::move(counts)));
  out.add_column("missing", Column(std::move(missing)));
  out.add_column("distinct", distinct.finish());
  out.add_column("mean", mean.finish());
  out.add_column("std", deviation.finish());
  out.add_column("min", min.finish());
  out.add_column("p25", q25.finish());
  out.add_column("median", median.finish());
  out.add_column("p75", q75.finish());
  out.add_column("max", max.finish());
  return out;
}

}  // namespace fde
