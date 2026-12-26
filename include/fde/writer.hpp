#pragma once

#include <string>
#include <string_view>

#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

enum class OutputFormat {
  Csv,
  JsonLines,  // one JSON object per line
  Text,       // aligned columns for reading in a terminal, numbers shortened to 6 digits
};

OutputFormat parse_output_format(std::string_view name);

// Writes to a file, or to stdout if the path is empty or "-".
//
// A regular file is first written under a temporary name and renamed when complete. A crash or a
// full disk therefore never leaves a half-written result, and writing over the input file is safe.
void write_table(const Table& table, const std::string& path, OutputFormat format, char delimiter,
                 ThreadPool& pool);

// The same content as a string.
std::string format_table(const Table& table, OutputFormat format, char delimiter, ThreadPool& pool);

// Atomically replaces a file with the given content (or prints it, for "-").
void write_text(const std::string& path, std::string_view content);

}  // namespace fde
