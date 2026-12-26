#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "fde/bitmap.hpp"
#include "fde/dictionary.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

enum class DataType { Int64, Float64, String };

std::string_view type_name(DataType type);
DataType parse_type_name(std::string_view name);

// Rows are numbered with 32 bits, which halves the size of every selection and sort buffer compared
// with size_t. Table refuses to hold more rows than this can address.
using RowId = std::uint32_t;

// Dictionary-encoded text: one 4-byte code per row. Tables derived from each other share the same
// immutable dictionary, so filtering or sorting never copies text.
struct StringValues {
  std::vector<StringDictionary::Code> codes;
  std::shared_ptr<const StringDictionary> dictionary = std::make_shared<StringDictionary>();
};

// One immutable, contiguous column plus a bitmap of its missing values.
//
// Invariants the rest of the engine relies on:
//   * the bitmap is empty when nothing is missing, so the common case can skip null checks;
//   * a missing row still has a slot in the values, holding zero;
//   * Float64 columns never contain NaN. NaN breaks ordering (it is not even equal to itself), so
//     anything that would produce one is stored as missing.
class Column {
 public:
  Column() = default;
  explicit Column(std::vector<std::int64_t> values, Bitmap nulls = {});
  explicit Column(std::vector<double> values, Bitmap nulls = {});
  explicit Column(StringValues values, Bitmap nulls = {});

  DataType type() const { return static_cast<DataType>(values_.index()); }
  bool is_numeric() const { return type() != DataType::String; }
  std::size_t size() const;

  bool has_nulls() const { return !nulls_.empty(); }
  bool is_null(std::size_t row) const { return has_nulls() && nulls_.test(row); }
  std::size_t null_count() const { return null_count_; }

  // Typed access. Asking for the wrong type throws std::bad_variant_access.
  std::span<const std::int64_t> ints() const { return std::get<0>(values_); }
  std::span<const double> doubles() const { return std::get<1>(values_); }
  std::span<const StringDictionary::Code> codes() const { return std::get<2>(values_).codes; }
  const StringDictionary& dictionary() const { return *std::get<2>(values_).dictionary; }
  std::string_view string_at(std::size_t row) const { return dictionary().at(codes()[row]); }

  // Numeric value as a double. Integers beyond 2^53 lose precision here.
  double number_at(std::size_t row) const {
    return type() == DataType::Int64 ? static_cast<double>(ints()[row]) : doubles()[row];
  }

  // New column holding the given rows, in the given order.
  Column take(std::span<const RowId> rows, ThreadPool& pool) const;

  std::size_t memory_bytes() const;

 private:
  // The order of the alternatives must match DataType.
  std::variant<std::vector<std::int64_t>, std::vector<double>, StringValues> values_;
  Bitmap nulls_;
  std::size_t null_count_ = 0;
};

}  // namespace fde
