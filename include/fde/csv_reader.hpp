#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

enum class BadRowPolicy { Fail, Skip };

struct CsvReadOptions {
  char delimiter = ',';
  bool has_header = true;

  // Unquoted fields with exactly this text are missing values. An empty field is always missing.
  std::vector<std::string> null_tokens = {"NA", "N/A", "NaN", "nan", "null", "NULL"};

  // Load only these columns, in file order. Skipping a column avoids the expensive part (number
  // conversion and storage), so queries that touch few columns of a wide file are much faster.
  std::optional<std::vector<std::string>> columns;

  // Types for columns that should not be inferred, for example an ID like "00123".
  std::map<std::string, DataType> types;

  // What to do with rows that have too many or too few fields.
  BadRowPolicy bad_rows = BadRowPolicy::Fail;

  // Approximate size of the pieces parsed in parallel. 0 picks one from the file size.
  std::size_t chunk_bytes = 0;
};

// Parses RFC 4180 CSV: quoted fields may contain delimiters, line breaks and doubled quotes. A
// quote inside an unquoted field is an error. Lines may end in \n or \r\n, and blank lines are
// ignored.
Table read_csv(std::string_view text, const CsvReadOptions& options, ThreadPool& pool);
Table read_csv_file(const std::string& path, const CsvReadOptions& options, ThreadPool& pool);

// Column names only, without reading the rest of the data.
std::vector<std::string> read_csv_header(std::string_view text, const CsvReadOptions& options);

}  // namespace fde
