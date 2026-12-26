#pragma once

#include <vector>

#include "fde/expression.hpp"
#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

// Rows for which the condition is true, in ascending order.
//
// Missing values follow SQL: any comparison with a missing value is neither true nor false, so the
// row is not selected, and `not (x > 5)` does not select it either. Use `x is null` to find them.
std::vector<RowId> filter_rows(const Table& table, const Expr& condition, ThreadPool& pool);

// Computes a new column. Arithmetic is done in double precision and undefined results, such as the
// logarithm of a negative number, become missing values.
Column compute_column(const Table& table, const Expr& expression, ThreadPool& pool);

}  // namespace fde
