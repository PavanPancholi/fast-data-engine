#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

struct Aggregate {
  enum class Function { Count, Sum, Mean, Min, Max, Std, Var };
  Function function;
  std::string column;  // empty only for count(), which counts rows

  // Name of the result column, for example "mean_expression", or "count" for count().
  std::string output_name() const;
};

// Parses a list such as "count(), mean(expression), max(age)".
std::vector<Aggregate> parse_aggregates(std::string_view text);

// One row per distinct combination of the `keys` columns, in order of first appearance. A missing
// key forms its own group. Missing values are ignored by the aggregates.
Table group_by(const Table& table, std::span<const std::string> keys,
               std::span<const Aggregate> aggregates, ThreadPool& pool);

}  // namespace fde
