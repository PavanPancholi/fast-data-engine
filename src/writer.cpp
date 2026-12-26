#include "fde/writer.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <utility>
#include <vector>

#include "fde/error.hpp"
#include "fde/number_format.hpp"

namespace fde {
namespace {

constexpr std::size_t kRowsPerBlock = 16384;

using Sink = std::function<void(std::string_view)>;

// ---------------------------------------------------------------------------------------------
// Output files

class OutputFile {
 public:
  explicit OutputFile(const std::string& path) : path_(path) {
    if (path.empty() || path == "-") {
      file_ = stdout;
      path_ = "standard output";
      return;
    }
    // Devices and pipes such as /dev/null cannot be replaced by renaming, so write to them
    // directly.
    std::error_code ignored;
    const auto status = std::filesystem::status(path, ignored);
    const bool special =
        std::filesystem::exists(status) && !std::filesystem::is_regular_file(status);
    written_path_ = special ? path : path + ".tmp" + std::to_string(::getpid());
    rename_when_done_ = !special;
    file_ = std::fopen(written_path_.c_str(), "wb");
    if (file_ == nullptr) fail("create");
  }

  ~OutputFile() {
    if (file_ != nullptr && file_ != stdout) std::fclose(file_);
    if (rename_when_done_) std::remove(written_path_.c_str());  // only reached when unfinished
  }
  OutputFile(const OutputFile&) = delete;
  OutputFile& operator=(const OutputFile&) = delete;

  void write(std::string_view text) {
    if (std::fwrite(text.data(), 1, text.size(), file_) != text.size()) fail("write to");
  }

  void finish() {
    if (file_ == stdout) {
      if (std::fflush(stdout) != 0) fail("write to");
      return;
    }
    std::FILE* file = file_;
    file_ = nullptr;
    if (std::fclose(file) != 0) fail("write to");
    if (!rename_when_done_) return;
    if (std::rename(written_path_.c_str(), path_.c_str()) != 0) fail("create");
    rename_when_done_ = false;
  }

 private:
  [[noreturn]] void fail(const std::string& action) const {
    throw Error("cannot " + action + " '" + path_ + "': " + std::strerror(errno));
  }

  std::string path_;
  std::string written_path_;
  std::FILE* file_ = nullptr;
  bool rename_when_done_ = false;
};

// ---------------------------------------------------------------------------------------------
// CSV

// Quotes text only when needed: when it contains special characters, or when reading it back would
// otherwise turn it into a missing value.
void append_csv_text(std::string& out, std::string_view text, char delimiter) {
  static constexpr std::array<std::string_view, 7> kLooksMissing = {"",    "NA",   "N/A", "NaN",
                                                                    "nan", "null", "NULL"};
  const auto special = [&](char c) { return c == delimiter || c == '"' || c == '\n' || c == '\r'; };
  if (std::none_of(text.begin(), text.end(), special) &&
      std::find(kLooksMissing.begin(), kLooksMissing.end(), text) == kLooksMissing.end()) {
    out += text;
    return;
  }
  out += '"';
  for (const char c : text) {
    if (c == '"') out += '"';
    out += c;
  }
  out += '"';
}

void append_csv_row(std::string& out, const Table& table, std::size_t row, char delimiter) {
  for (std::size_t i = 0; i < table.column_count(); ++i) {
    if (i > 0) out += delimiter;
    const Column& column = table.column(i);
    if (column.is_null(row)) {
      // With a single column an empty field would be a blank line, which readers skip.
      if (table.column_count() == 1) out += "NA";
      continue;
    }
    switch (column.type()) {
      case DataType::Int64:
        append_number(out, column.ints()[row]);
        break;
      case DataType::Float64:
        append_number(out, column.doubles()[row]);
        break;
      case DataType::String:
        append_csv_text(out, column.string_at(row), delimiter);
        break;
    }
  }
  out += '\n';
}

// ---------------------------------------------------------------------------------------------
// JSON

void append_json_text(std::string& out, std::string_view text) {
  out += '"';
  for (const char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          std::array<char, 8> escaped{};
          std::snprintf(escaped.data(), escaped.size(), "\\u%04x", static_cast<unsigned>(c));
          out += escaped.data();
        } else {
          out += c;
        }
    }
  }
  out += '"';
}

void append_json_row(std::string& out, const Table& table, std::size_t row) {
  out += '{';
  for (std::size_t i = 0; i < table.column_count(); ++i) {
    if (i > 0) out += ',';
    append_json_text(out, table.name(i));
    out += ':';
    const Column& column = table.column(i);
    if (column.is_null(row)) {
      out += "null";
    } else if (column.type() == DataType::Int64) {
      append_number(out, column.ints()[row]);
    } else if (column.type() == DataType::Float64) {
      // JSON has no way to write infinity.
      if (std::isfinite(column.doubles()[row])) {
        append_number(out, column.doubles()[row]);
      } else {
        out += "null";
      }
    } else {
      append_json_text(out, column.string_at(row));
    }
  }
  out += "}\n";
}

// ---------------------------------------------------------------------------------------------
// Aligned text

std::string text_cell(const Column& column, std::size_t row) {
  if (column.is_null(row)) return "-";
  if (column.type() == DataType::String) return std::string(column.string_at(row));
  if (column.type() == DataType::Int64) return std::to_string(column.ints()[row]);
  const double value = column.doubles()[row];
  std::array<char, 40> buffer{};
  // Whole numbers such as counts are clearer without an exponent.
  const bool whole = std::abs(value) < 1e15 && value == std::floor(value);
  std::snprintf(buffer.data(), buffer.size(), whole ? "%.0f" : "%.6g", value);
  return buffer.data();
}

// Columns in a terminal, so continuation bytes of UTF-8 characters do not count.
std::size_t display_width(std::string_view text) {
  return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) {
    return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  }));
}

void write_text_table(const Table& table, const Sink& sink) {
  std::vector<std::vector<std::string>> cells(table.column_count());
  std::vector<std::size_t> widths(table.column_count());
  for (std::size_t i = 0; i < table.column_count(); ++i) {
    cells[i].push_back(table.name(i));
    for (std::size_t row = 0; row < table.row_count(); ++row) {
      cells[i].push_back(text_cell(table.column(i), row));
    }
    for (const std::string& cell : cells[i]) widths[i] = std::max(widths[i], display_width(cell));
  }
  for (std::size_t line = 0; line <= table.row_count(); ++line) {
    std::string out;
    for (std::size_t i = 0; i < table.column_count(); ++i) {
      const std::string& cell = cells[i][line];
      const std::string padding(widths[i] - display_width(cell), ' ');
      if (i > 0) out += "  ";
      out += table.column(i).is_numeric() ? padding + cell : cell + padding;
    }
    out.erase(out.find_last_not_of(' ') + 1);
    sink(out + '\n');
    if (line == 0) {
      std::string rule;
      for (std::size_t i = 0; i < widths.size(); ++i) {
        rule += (i > 0 ? "  " : "") + std::string(widths[i], '-');
      }
      sink(rule + '\n');
    }
  }
}

// ---------------------------------------------------------------------------------------------

// Formats blocks of rows in parallel and hands them to the sink in order. Only a few blocks exist
// at a time, so writing a huge table does not need memory for its complete text.
void write_rows(const Table& table, OutputFormat format, char delimiter, ThreadPool& pool,
                const Sink& sink) {
  const std::size_t blocks = task_count_for(table.row_count(), kRowsPerBlock);
  std::vector<std::string> buffers(pool.thread_count() * 4);
  for (std::size_t first = 0; first < blocks; first += buffers.size()) {
    const std::size_t batch = std::min(buffers.size(), blocks - first);
    pool.parallel_for(batch, [&](std::size_t i) {
      const std::size_t begin = (first + i) * kRowsPerBlock;
      const std::size_t end = std::min(begin + kRowsPerBlock, table.row_count());
      // Build the text in a local variable. Appending straight to buffers[i] updates its size on every
      // call, and neighbouring strings share a cache line, so the threads would keep stealing that
      // line from each other (false sharing). That made 4 threads slower than 1.
      std::string text = std::move(buffers[i]);
      text.clear();
      for (std::size_t row = begin; row < end; ++row) {
        if (format == OutputFormat::Csv) {
          append_csv_row(text, table, row, delimiter);
        } else {
          append_json_row(text, table, row);
        }
      }
      buffers[i] = std::move(text);
    });
    for (std::size_t i = 0; i < batch; ++i) sink(buffers[i]);
  }
}

void write_to(const Table& table, OutputFormat format, char delimiter, ThreadPool& pool,
              const Sink& sink) {
  if (format == OutputFormat::Text) {
    write_text_table(table, sink);
    return;
  }
  if (format == OutputFormat::Csv) {
    std::string header;
    for (std::size_t i = 0; i < table.column_count(); ++i) {
      if (i > 0) header += delimiter;
      append_csv_text(header, table.name(i), delimiter);
    }
    sink(header + '\n');
  }
  write_rows(table, format, delimiter, pool, sink);
}

}  // namespace

OutputFormat parse_output_format(std::string_view name) {
  if (name == "csv") return OutputFormat::Csv;
  if (name == "jsonl") return OutputFormat::JsonLines;
  if (name == "text") return OutputFormat::Text;
  throw Error("unknown format '" + std::string(name) + "' (expected csv, jsonl or text)");
}

void write_table(const Table& table, const std::string& path, OutputFormat format, char delimiter,
                 ThreadPool& pool) {
  OutputFile file(path);
  write_to(table, format, delimiter, pool, [&](std::string_view text) { file.write(text); });
  file.finish();
}

std::string format_table(const Table& table, OutputFormat format, char delimiter,
                         ThreadPool& pool) {
  std::string out;
  write_to(table, format, delimiter, pool, [&](std::string_view text) { out += text; });
  return out;
}

void write_text(const std::string& path, std::string_view content) {
  OutputFile file(path);
  file.write(content);
  file.finish();
}

}  // namespace fde
