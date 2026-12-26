#include "fde/table.hpp"

#include <algorithm>
#include <limits>
#include <numeric>
#include <utility>

#include "fde/error.hpp"

namespace fde {

void throw_unknown_column(std::string_view name, std::span<const std::string> known) {
  constexpr std::size_t kMaxListed = 20;
  std::string message = "unknown column '" + std::string(name) + "'; available columns:";
  for (std::size_t i = 0; i < std::min(known.size(), kMaxListed); ++i) {
    message += (i == 0 ? " " : ", ") + known[i];
  }
  if (known.size() > kMaxListed) {
    message += ", ... (" + std::to_string(known.size()) + " in total)";
  }
  throw Error(message);
}

void Table::add_column(std::string name, Column column) {
  if (has_column(name)) throw Error("column '" + name + "' already exists");
  if (columns_.empty()) {
    if (column.size() > std::numeric_limits<RowId>::max()) {
      throw Error("tables are limited to 4,294,967,295 rows");
    }
    row_count_ = column.size();
  } else if (column.size() != row_count_) {
    throw Error("column '" + name + "' has " + std::to_string(column.size()) +
                " rows but the table has " + std::to_string(row_count_));
  }
  names_.push_back(std::move(name));
  columns_.push_back(std::move(column));
}

bool Table::has_column(std::string_view name) const {
  return std::find(names_.begin(), names_.end(), name) != names_.end();
}

const Column& Table::column(std::string_view name) const {
  const auto found = std::find(names_.begin(), names_.end(), name);
  if (found == names_.end()) throw_unknown_column(name, names_);
  return columns_[static_cast<std::size_t>(found - names_.begin())];
}

Table Table::select(std::span<const std::string> names) const {
  Table out;
  for (const std::string& name : names) out.add_column(name, column(name));
  return out;
}

Table Table::take(std::span<const RowId> rows, ThreadPool& pool) const {
  Table out;
  for (std::size_t i = 0; i < columns_.size(); ++i) {
    out.add_column(names_[i], columns_[i].take(rows, pool));
  }
  return out;
}

Table Table::head(std::size_t count, ThreadPool& pool) const {
  std::vector<RowId> rows(std::min(count, row_count_));
  std::iota(rows.begin(), rows.end(), RowId{0});
  return take(rows, pool);
}

std::size_t Table::memory_bytes() const {
  std::size_t total = 0;
  for (const Column& column : columns_) total += column.memory_bytes();
  return total;
}

}  // namespace fde
