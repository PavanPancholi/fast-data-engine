#pragma once

#include <gtest/gtest.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "fde/csv_reader.hpp"
#include "fde/error.hpp"
#include "fde/table.hpp"
#include "fde/writer.hpp"

namespace fde::testing {

inline ThreadPool& pool() {
  static ThreadPool instance(4);
  return instance;
}

inline Table table_from(const std::string& csv, const CsvReadOptions& options = {}) {
  return read_csv(csv, options, pool());
}

inline std::string to_csv(const Table& table) {
  return format_table(table, OutputFormat::Csv, ',', pool());
}

inline Column int_column(const std::vector<std::optional<std::int64_t>>& cells) {
  std::vector<std::int64_t> values;
  Bitmap nulls;
  for (const auto& cell : cells) {
    values.push_back(cell.value_or(0));
    nulls.push_back(!cell);
  }
  return Column(std::move(values), std::move(nulls));
}

inline Column double_column(const std::vector<std::optional<double>>& cells) {
  std::vector<double> values;
  Bitmap nulls;
  for (const auto& cell : cells) {
    values.push_back(cell.value_or(0));
    nulls.push_back(!cell);
  }
  return Column(std::move(values), std::move(nulls));
}

// Checks that `action` throws fde::Error and that the message mentions `expected`.
inline void expect_error(const std::function<void()>& action, const std::string& expected) {
  try {
    action();
    ADD_FAILURE() << "expected an error mentioning: " << expected;
  } catch (const Error& error) {
    EXPECT_NE(std::string(error.what()).find(expected), std::string::npos)
        << "actual message: " << error.what();
  }
}

}  // namespace fde::testing
