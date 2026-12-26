#include "fde/column.hpp"

#include <string>
#include <utility>

#include "fde/error.hpp"

namespace fde {
namespace {

template <typename Value>
std::vector<Value> take_values(std::span<const Value> values, std::span<const RowId> rows,
                               ThreadPool& pool) {
  std::vector<Value> out(rows.size());
  pool.parallel_rows(rows.size(), [&](std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) out[i] = values[rows[i]];
  });
  return out;
}

}  // namespace

std::string_view type_name(DataType type) {
  switch (type) {
    case DataType::Int64:
      return "int";
    case DataType::Float64:
      return "float";
    default:
      return "string";
  }
}

DataType parse_type_name(std::string_view name) {
  if (name == "int") return DataType::Int64;
  if (name == "float") return DataType::Float64;
  if (name == "string") return DataType::String;
  throw Error("unknown type '" + std::string(name) + "' (expected int, float or string)");
}

Column::Column(std::vector<std::int64_t> values, Bitmap nulls)
    : values_(std::move(values)), nulls_(std::move(nulls)), null_count_(nulls_.count()) {
  if (null_count_ == 0) nulls_ = {};
}

Column::Column(std::vector<double> values, Bitmap nulls)
    : values_(std::move(values)), nulls_(std::move(nulls)), null_count_(nulls_.count()) {
  if (null_count_ == 0) nulls_ = {};
}

Column::Column(StringValues values, Bitmap nulls)
    : values_(std::move(values)), nulls_(std::move(nulls)), null_count_(nulls_.count()) {
  if (null_count_ == 0) nulls_ = {};
}

std::size_t Column::size() const {
  switch (type()) {
    case DataType::Int64:
      return ints().size();
    case DataType::Float64:
      return doubles().size();
    default:
      return codes().size();
  }
}

Column Column::take(std::span<const RowId> rows, ThreadPool& pool) const {
  Bitmap nulls;
  if (has_nulls()) {
    nulls = Bitmap(rows.size());
    pool.parallel_rows(rows.size(), [&](std::size_t begin, std::size_t end) {
      for (std::size_t i = begin; i < end; ++i) {
        if (nulls_.test(rows[i])) nulls.set(i);
      }
    });
  }
  switch (type()) {
    case DataType::Int64:
      return Column(take_values(ints(), rows, pool), std::move(nulls));
    case DataType::Float64:
      return Column(take_values(doubles(), rows, pool), std::move(nulls));
    default:
      return Column(StringValues{take_values(codes(), rows, pool),
                                 std::get<StringValues>(values_).dictionary},
                    std::move(nulls));
  }
}

std::size_t Column::memory_bytes() const {
  switch (type()) {
    case DataType::Int64:
      return nulls_.memory_bytes() + ints().size_bytes();
    case DataType::Float64:
      return nulls_.memory_bytes() + doubles().size_bytes();
    default:
      return nulls_.memory_bytes() + codes().size_bytes() + dictionary().memory_bytes();
  }
}

}  // namespace fde
