// Parallel CSV parsing. The steps are:
//
//   1. Split the file into chunks that start exactly at a record boundary.
//   2. Guess each column's type from the first records.
//   3. Parse all chunks in parallel, each into its own private column pieces.
//   4. If a value did not fit the guess, parse just that column again with a wider type.
//   5. Stitch the pieces together, in file order.
//
// See docs/architecture.md for why each step works the way it does.

#include "fde/csv_reader.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <numeric>
#include <set>
#include <span>
#include <utility>

#include "fde/error.hpp"
#include "fde/log.hpp"
#include "fde/mapped_file.hpp"
#include "fde/number_format.hpp"

namespace fde {
namespace {

constexpr std::size_t kInferenceRecords = 1000;
constexpr std::size_t kMinChunkBytes = std::size_t{1} << 20;
constexpr std::size_t kNotSelected = static_cast<std::size_t>(-1);

// ---------------------------------------------------------------------------------------------
// Reading single fields

struct Field {
  std::string_view text;  // without the surrounding quotes
  bool quoted = false;
  bool has_escapes = false;  // contains doubled quotes that still have to be collapsed
  bool ends_record = false;
};

// Walks over the fields of a piece of CSV text.
class FieldReader {
 public:
  // `file` is the whole input. It is only used to work out line numbers for error messages.
  FieldReader(std::string_view file, std::size_t begin, std::size_t end, char delimiter)
      : file_(file), position_(begin), end_(end), delimiter_(delimiter) {
    stops_scan_[static_cast<unsigned char>(delimiter)] = true;
    stops_scan_[static_cast<unsigned char>('\n')] = true;
    stops_scan_[static_cast<unsigned char>('"')] = true;
  }

  std::size_t position() const { return position_; }

  // Moves past blank lines. Returns false at the end of the input.
  bool start_record() {
    while (position_ < end_) {
      if (file_[position_] == '\n') {
        ++position_;
      } else if (file_[position_] == '\r' && position_ + 1 < end_ && file_[position_ + 1] == '\n') {
        position_ += 2;
      } else {
        return true;
      }
    }
    return false;
  }

  Field next() {
    if (position_ < end_ && file_[position_] == '"') return next_quoted();

    const char* data = file_.data();
    const std::size_t begin = position_;
    std::size_t p = position_;
    while (p < end_ && !stops_scan_[static_cast<unsigned char>(data[p])]) ++p;

    Field field;
    if (p < end_ && data[p] == '"') fail(p, "unexpected quote inside an unquoted field");
    field.ends_record = p == end_ || data[p] == '\n';
    std::size_t text_end = p;
    if (field.ends_record && text_end > begin && data[text_end - 1] == '\r') --text_end;
    field.text = file_.substr(begin, text_end - begin);
    position_ = std::min(p + 1, end_);
    // A delimiter as the very last byte means one more, empty, field follows.
    if (p < end_ && p + 1 == end_ && data[p] == delimiter_) trailing_empty_field_ = true;
    return field;
  }

  // True when the input ended right after a delimiter, so an empty field is still owed.
  bool take_trailing_empty_field() { return std::exchange(trailing_empty_field_, false); }

  [[noreturn]] void fail(std::size_t offset, const std::string& message) const {
    const auto line =
        1 + std::count(file_.begin(), file_.begin() + static_cast<std::ptrdiff_t>(offset), '\n');
    throw Error("line " + std::to_string(line) + ": " + message);
  }

 private:
  Field next_quoted() {
    const std::size_t open = position_;
    Field field;
    field.quoted = true;
    std::size_t p = open + 1;
    while (true) {
      p = file_.find('"', p);
      if (p == std::string_view::npos || p >= end_) fail(open, "quoted field is never closed");
      if (p + 1 < end_ && file_[p + 1] == '"') {
        field.has_escapes = true;
        p += 2;
        continue;
      }
      break;
    }
    field.text = file_.substr(open + 1, p - open - 1);
    ++p;  // past the closing quote
    if (p + 1 < end_ && file_[p] == '\r' && file_[p + 1] == '\n') ++p;
    if (p < end_ && file_[p] != '\n' && file_[p] != delimiter_) {
      fail(p, "unexpected text after a closing quote");
    }
    field.ends_record = p >= end_ || file_[p] == '\n';
    if (p < end_ && p + 1 == end_ && file_[p] == delimiter_) trailing_empty_field_ = true;
    position_ = std::min(p + 1, end_);
    return field;
  }

  std::string_view file_;
  std::size_t position_;
  std::size_t end_;
  char delimiter_;
  std::array<bool, 256> stops_scan_{};
  bool trailing_empty_field_ = false;
};

// The field's text with doubled quotes collapsed. `scratch` provides storage when needed.
std::string_view unescape(const Field& field, std::string& scratch) {
  if (!field.has_escapes) return field.text;
  scratch.clear();
  for (std::size_t i = 0; i < field.text.size(); ++i) {
    scratch += field.text[i];
    if (field.text[i] == '"') ++i;  // skip the second quote of the pair
  }
  return scratch;
}

bool is_missing(const Field& field, const CsvReadOptions& options) {
  if (field.quoted) return false;
  if (field.text.empty()) return true;
  return std::find(options.null_tokens.begin(), options.null_tokens.end(), field.text) !=
         options.null_tokens.end();
}

// ---------------------------------------------------------------------------------------------
// Header

struct Header {
  std::vector<std::string> names;
  std::size_t data_begin = 0;
};

// Fills in names for unnamed columns and makes repeated names unique, as many exported gene
// expression tables leave the first header cell empty.
void repair_names(std::vector<std::string>& names) {
  std::set<std::string> used;
  for (std::size_t i = 0; i < names.size(); ++i) {
    const std::string base = names[i].empty() ? "column_" + std::to_string(i + 1) : names[i];
    std::string candidate = base;
    for (int suffix = 2; used.count(candidate) != 0; ++suffix) {
      candidate = base + "_" + std::to_string(suffix);
    }
    used.insert(candidate);
    names[i] = candidate;
  }
}

Header read_header(std::string_view text, const CsvReadOptions& options) {
  if (options.delimiter == '"' || options.delimiter == '\n' || options.delimiter == '\r') {
    throw Error("the delimiter cannot be a quote or a line break");
  }
  Header header;
  constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
  if (text.substr(0, kByteOrderMark.size()) == kByteOrderMark) {
    header.data_begin = kByteOrderMark.size();
  }

  FieldReader reader(text, header.data_begin, text.size(), options.delimiter);
  if (!reader.start_record()) throw Error("the input is empty");
  std::string scratch;
  bool more = true;
  while (more) {
    const Field field = reader.next();
    header.names.emplace_back(options.has_header ? unescape(field, scratch) : std::string_view{});
    more = !field.ends_record;
    if (reader.take_trailing_empty_field()) {
      header.names.emplace_back();
      more = false;
    }
  }
  if (options.has_header) header.data_begin = reader.position();
  repair_names(header.names);
  return header;
}

// ---------------------------------------------------------------------------------------------
// Splitting the file

// Returns offsets b[0] < b[1] < ... such that every b[i] is the start of a record.
//
// The difficulty is that a line break inside a quoted field does not end a record, and a thread
// that jumps into the middle of a file cannot tell whether it landed inside quotes. The trick: a
// position is inside quotes exactly when an odd number of quote characters come before it (an
// escaped "" adds two, so it does not matter). Counting quotes is fast and parallel, and a running
// total over the chunks then gives the state at each chunk's start.
std::vector<std::size_t> find_record_boundaries(std::string_view text, std::size_t data_begin,
                                                std::size_t chunk_bytes, ThreadPool& pool) {
  const std::size_t size = text.size() - data_begin;
  const std::size_t chunks = std::max<std::size_t>(1, (size + chunk_bytes - 1) / chunk_bytes);
  const auto nominal_start = [&](std::size_t chunk) {
    return std::min(data_begin + chunk * chunk_bytes, text.size());
  };

  std::vector<std::size_t> quotes_before(chunks + 1, 0);
  pool.parallel_for(chunks, [&](std::size_t chunk) {
    const std::string_view piece =
        text.substr(nominal_start(chunk), nominal_start(chunk + 1) - nominal_start(chunk));
    quotes_before[chunk + 1] =
        static_cast<std::size_t>(std::count(piece.begin(), piece.end(), '"'));
  });
  std::partial_sum(quotes_before.begin(), quotes_before.end(), quotes_before.begin());

  std::vector<std::size_t> boundaries{data_begin};
  for (std::size_t chunk = 1; chunk < chunks; ++chunk) {
    // Move forward from the nominal start to just after the first line break outside quotes.
    bool inside_quotes = quotes_before[chunk] % 2 == 1;
    std::size_t p = nominal_start(chunk);
    if (p <= boundaries.back()) continue;  // a long record already swallowed this chunk
    for (; p < text.size(); ++p) {
      if (text[p] == '"') inside_quotes = !inside_quotes;
      if (text[p] == '\n' && !inside_quotes) break;
    }
    if (p + 1 >= text.size()) break;
    boundaries.push_back(p + 1);
  }
  boundaries.push_back(text.size());
  return boundaries;
}

// ---------------------------------------------------------------------------------------------
// Types

// The narrowest type able to hold both `current` and this text. Types only ever widen, in the order
// int -> float -> string.
DataType widen_to_fit(DataType current, std::string_view text) {
  if (current == DataType::Int64 && parse_int64(text)) return DataType::Int64;
  if (current != DataType::String && parse_double(text)) return DataType::Float64;
  return DataType::String;
}

std::vector<DataType> infer_types(std::string_view text, const Header& header,
                                  const CsvReadOptions& options) {
  std::vector<DataType> types(header.names.size(), DataType::Int64);
  std::vector<bool> seen_value(header.names.size(), false);
  FieldReader reader(text, header.data_begin, text.size(), options.delimiter);
  for (std::size_t record = 0; record < kInferenceRecords && reader.start_record(); ++record) {
    for (std::size_t column = 0;; ++column) {
      const Field field = reader.next();
      if (column < types.size() && !is_missing(field, options) &&
          !(field.quoted && field.text.empty())) {
        types[column] = widen_to_fit(types[column], field.text);
        seen_value[column] = true;
      }
      if (reader.take_trailing_empty_field() || field.ends_record) break;
    }
  }
  // Nothing but missing values: a float column is the most useful guess for scientific data.
  for (std::size_t column = 0; column < types.size(); ++column) {
    if (!seen_value[column]) types[column] = DataType::Float64;
  }
  return types;
}

// ---------------------------------------------------------------------------------------------
// Parsing chunks

// One column's values from one chunk. Owned by a single thread while parsing, so no locks needed.
class ColumnPiece {
 public:
  explicit ColumnPiece(DataType type) : type_(type), needed_type_(type) {}

  void append(const Field& field, bool missing, std::string& scratch) {
    // After a value that did not fit, only keep track of how wide the type has to become.
    if (needs_wider_type()) {
      if (!missing && !field.text.empty()) needed_type_ = widen_to_fit(needed_type_, field.text);
      return;
    }
    // Quoted empty text is a real, empty string, but it cannot be a number.
    if (type_ != DataType::String && field.text.empty()) missing = true;

    switch (type_) {
      case DataType::Int64:
        append_number(missing ? 0 : parse_int64(field.text), ints_, field);
        break;
      case DataType::Float64:
        append_number(missing ? 0.0 : parse_double(field.text), doubles_, field);
        break;
      case DataType::String:
        codes_.push_back(missing ? 0 : dictionary_.intern(unescape(field, scratch)));
        break;
    }
    if (missing) null_rows_.push_back(static_cast<RowId>(rows_));
    ++rows_;
  }

  bool needs_wider_type() const { return needed_type_ != type_; }
  DataType needed_type() const { return needed_type_; }

  const std::vector<std::int64_t>& ints() const { return ints_; }
  const std::vector<double>& doubles() const { return doubles_; }
  const std::vector<StringDictionary::Code>& codes() const { return codes_; }
  const StringDictionary& dictionary() const { return dictionary_; }
  const std::vector<RowId>& null_rows() const { return null_rows_; }

 private:
  template <typename Value>
  void append_number(std::optional<Value> value, std::vector<Value>& values, const Field& field) {
    if (value) {
      values.push_back(*value);
    } else {
      needed_type_ = widen_to_fit(type_, field.text);
      values = {};  // these values will be parsed again, so free them now
    }
  }

  DataType type_;
  DataType needed_type_;
  std::size_t rows_ = 0;
  std::vector<std::int64_t> ints_;
  std::vector<double> doubles_;
  std::vector<StringDictionary::Code> codes_;
  StringDictionary dictionary_;
  std::vector<RowId> null_rows_;
};

struct ChunkResult {
  std::vector<ColumnPiece> pieces;  // one per requested column
  std::size_t rows = 0;
  std::size_t skipped_rows = 0;
};

struct ParseRequest {
  std::vector<std::size_t> file_columns;  // positions in the file
  std::vector<DataType> types;            // same order as file_columns
};

ChunkResult parse_chunk(std::string_view text, std::size_t begin, std::size_t end,
                        const ParseRequest& request, std::size_t file_column_count,
                        const CsvReadOptions& options) {
  ChunkResult result;
  for (const DataType type : request.types) result.pieces.emplace_back(type);
  std::vector<std::size_t> piece_of(file_column_count, kNotSelected);
  for (std::size_t i = 0; i < request.file_columns.size(); ++i)
    piece_of[request.file_columns[i]] = i;

  FieldReader reader(text, begin, end, options.delimiter);
  std::vector<Field> record(file_column_count);
  std::string scratch;
  while (reader.start_record()) {
    // Collect the whole record before storing anything, so a malformed row leaves no trace.
    const std::size_t record_begin = reader.position();
    std::size_t field_count = 0;
    bool more = true;
    while (more) {
      const Field field = reader.next();
      if (field_count < file_column_count) record[field_count] = field;
      ++field_count;
      more = !field.ends_record;
      if (reader.take_trailing_empty_field()) {
        if (field_count < file_column_count) record[field_count] = Field{};
        ++field_count;
        more = false;
      }
    }
    if (field_count != file_column_count) {
      if (options.bad_rows == BadRowPolicy::Fail) {
        reader.fail(record_begin, "expected " + std::to_string(file_column_count) +
                                      " fields but found " + std::to_string(field_count));
      }
      ++result.skipped_rows;
      continue;
    }
    for (std::size_t column = 0; column < file_column_count; ++column) {
      if (piece_of[column] == kNotSelected) continue;
      const Field& field = record[column];
      result.pieces[piece_of[column]].append(field, is_missing(field, options), scratch);
    }
    ++result.rows;
  }
  return result;
}

// ---------------------------------------------------------------------------------------------
// Putting the pieces together

// Copies every chunk's values to its final place. All destinations are known up front, so the
// copies run in parallel without any locking.
template <typename Value, typename GetValues>
std::vector<Value> concatenate(std::size_t total_rows, std::span<const std::size_t> first_row,
                               ThreadPool& pool, GetValues get_values) {
  std::vector<Value> out(total_rows);
  pool.parallel_for(first_row.size(), [&](std::size_t chunk) {
    const std::vector<Value>& values = get_values(chunk);
    std::copy(values.begin(), values.end(),
              out.begin() + static_cast<std::ptrdiff_t>(first_row[chunk]));
  });
  return out;
}

Column assemble_column(std::vector<ColumnPiece>& pieces, DataType type, std::size_t total_rows,
                       std::span<const std::size_t> first_row, ThreadPool& pool) {
  Bitmap nulls;
  for (std::size_t chunk = 0; chunk < pieces.size(); ++chunk) {
    if (pieces[chunk].null_rows().empty()) continue;
    if (nulls.empty()) nulls = Bitmap(total_rows);
    for (const RowId row : pieces[chunk].null_rows()) nulls.set(first_row[chunk] + row);
  }

  if (type == DataType::Int64) {
    return Column(
        concatenate<std::int64_t>(total_rows, first_row, pool,
                                  [&](std::size_t c) -> auto& { return pieces[c].ints(); }),
        std::move(nulls));
  }
  if (type == DataType::Float64) {
    return Column(concatenate<double>(total_rows, first_row, pool,
                                      [&](std::size_t c) -> auto& { return pieces[c].doubles(); }),
                  std::move(nulls));
  }

  // Each chunk numbered its strings independently. Merge the dictionaries in file order, then
  // translate every chunk's codes to the merged numbering.
  auto dictionary = std::make_shared<StringDictionary>();
  std::vector<std::vector<StringDictionary::Code>> translation(pieces.size());
  for (std::size_t chunk = 0; chunk < pieces.size(); ++chunk) {
    translation[chunk] = dictionary->merge(pieces[chunk].dictionary());
  }
  std::vector<StringDictionary::Code> codes(total_rows);
  pool.parallel_for(pieces.size(), [&](std::size_t chunk) {
    const auto& local_codes = pieces[chunk].codes();
    if (translation[chunk].empty()) return;  // only missing values, whose code stays 0
    for (std::size_t i = 0; i < local_codes.size(); ++i) {
      codes[first_row[chunk] + i] = translation[chunk][local_codes[i]];
    }
  });
  return Column(StringValues{std::move(codes), std::move(dictionary)}, std::move(nulls));
}

ParseRequest choose_columns(const Header& header, const std::vector<DataType>& inferred,
                            const CsvReadOptions& options) {
  const auto position_of = [&](const std::string& name) {
    const auto found = std::find(header.names.begin(), header.names.end(), name);
    if (found == header.names.end()) throw_unknown_column(name, header.names);
    return static_cast<std::size_t>(found - header.names.begin());
  };

  std::vector<bool> selected(header.names.size(), !options.columns.has_value());
  if (options.columns) {
    for (const std::string& name : *options.columns) selected[position_of(name)] = true;
  }
  std::vector<DataType> types = inferred;
  for (const auto& [name, type] : options.types) types[position_of(name)] = type;

  ParseRequest request;
  for (std::size_t column = 0; column < selected.size(); ++column) {
    if (!selected[column]) continue;
    request.file_columns.push_back(column);
    request.types.push_back(types[column]);
  }
  // Without any column there would be nothing to count rows with, so keep one.
  if (request.file_columns.empty()) {
    request.file_columns.push_back(0);
    request.types.push_back(types[0]);
  }
  return request;
}

}  // namespace

std::vector<std::string> read_csv_header(std::string_view text, const CsvReadOptions& options) {
  return read_header(text, options).names;
}

Table read_csv(std::string_view text, const CsvReadOptions& options, ThreadPool& pool) {
  const Header header = read_header(text, options);
  const std::size_t column_count = header.names.size();

  // Several chunks per thread, so one slow chunk does not leave the other threads idle.
  std::size_t chunk_bytes = options.chunk_bytes;
  if (chunk_bytes == 0) {
    chunk_bytes = std::max(kMinChunkBytes, text.size() / (pool.thread_count() * 8));
  }
  const std::vector<std::size_t> boundaries =
      find_record_boundaries(text, header.data_begin, chunk_bytes, pool);
  const std::size_t chunks = boundaries.size() - 1;

  ParseRequest request = choose_columns(header, infer_types(text, header, options), options);
  std::vector<Column> columns(column_count);
  const std::vector<std::size_t> loaded_columns = request.file_columns;

  std::size_t skipped_rows = 0;
  while (!request.file_columns.empty()) {
    std::vector<ChunkResult> results(chunks);
    pool.parallel_for(chunks, [&](std::size_t chunk) {
      results[chunk] = parse_chunk(text, boundaries[chunk], boundaries[chunk + 1], request,
                                   column_count, options);
    });

    std::vector<std::size_t> first_row(chunks);
    std::size_t total_rows = 0;
    skipped_rows = 0;
    for (std::size_t chunk = 0; chunk < chunks; ++chunk) {
      first_row[chunk] = total_rows;
      total_rows += results[chunk].rows;
      skipped_rows += results[chunk].skipped_rows;
    }

    // Decide which columns are complete and which need another pass with a wider type. A column can
    // need at most one: the parser has already looked at all its values and knows the final type.
    ParseRequest retry;
    std::vector<std::size_t> complete;
    for (std::size_t i = 0; i < request.file_columns.size(); ++i) {
      DataType needed = request.types[i];
      for (const ChunkResult& result : results) {
        needed = std::max(needed, result.pieces[i].needed_type());
      }
      if (needed == request.types[i]) {
        complete.push_back(i);
        continue;
      }
      const std::string& name = header.names[request.file_columns[i]];
      if (options.types.count(name) != 0) {
        throw Error("column '" + name + "' was requested as " +
                    std::string(type_name(request.types[i])) + " but contains " +
                    std::string(type_name(needed)) + " values");
      }
      log(LogLevel::Info, "column '" + name + "' looked like " +
                              std::string(type_name(request.types[i])) + " but needs " +
                              std::string(type_name(needed)) + "; reading it again");
      retry.file_columns.push_back(request.file_columns[i]);
      retry.types.push_back(needed);
    }

    pool.parallel_for(complete.size(), [&](std::size_t k) {
      const std::size_t i = complete[k];
      std::vector<ColumnPiece> pieces;
      pieces.reserve(chunks);
      for (ChunkResult& result : results) pieces.push_back(std::move(result.pieces[i]));
      columns[request.file_columns[i]] =
          assemble_column(pieces, request.types[i], total_rows, first_row, pool);
    });
    request = std::move(retry);
  }

  if (skipped_rows > 0) {
    log(LogLevel::Warning,
        "skipped " + std::to_string(skipped_rows) + " rows with the wrong number of fields");
  }
  Table table;
  for (const std::size_t column : loaded_columns) {
    table.add_column(header.names[column], std::move(columns[column]));
  }
  return table;
}

Table read_csv_file(const std::string& path, const CsvReadOptions& options, ThreadPool& pool) {
  const MappedFile file(path);
  try {
    return read_csv(file.bytes(), options, pool);
  } catch (const Error& error) {
    throw Error(path + ": " + error.what());
  }
}

}  // namespace fde
