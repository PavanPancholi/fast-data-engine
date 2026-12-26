#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "fde/column.hpp"

namespace fde {

// Named columns of equal length.
class Table {
 public:
  Table() = default;

  // Throws if the name is taken or the length differs from the existing columns.
  void add_column(std::string name, Column column);

  std::size_t row_count() const { return row_count_; }
  std::size_t column_count() const { return columns_.size(); }

  const std::string& name(std::size_t index) const { return names_[index]; }
  const std::vector<std::string>& names() const { return names_; }
  const Column& column(std::size_t index) const { return columns_[index]; }

  // Throws an error listing the available columns when the name does not exist.
  const Column& column(std::string_view name) const;
  bool has_column(std::string_view name) const;

  Table select(std::span<const std::string> names) const;
  Table take(std::span<const RowId> rows, ThreadPool& pool) const;
  Table head(std::size_t count, ThreadPool& pool) const;

  std::size_t memory_bytes() const;

 private:
  std::vector<std::string> names_;
  std::vector<Column> columns_;
  std::size_t row_count_ = 0;
};

// The error for a misspelled column, shared by everything that looks columns up by name.
[[noreturn]] void throw_unknown_column(std::string_view name, std::span<const std::string> known);

}  // namespace fde
