#pragma once

#include <bit>
#include <cstdint>
#include <vector>

#include "fde/column.hpp"

namespace fde {

// Maps values to unsigned integers that sort in the same order. With this, one sorting routine and
// one search routine work for every column type, and radix sort, which can only look at bits, works
// for negative numbers and floating point.

inline constexpr std::uint64_t kSignBit = std::uint64_t{1} << 63;

// Two's complement puts negative numbers after positive ones when read as unsigned. Flipping the
// sign bit moves them in front.
inline std::uint64_t order_key(std::int64_t value) {
  return static_cast<std::uint64_t>(value) ^ kSignBit;
}

// IEEE 754 doubles are ordered like integers, except that negative ones run backwards. So flip only
// the sign bit of positive numbers, and every bit of negative ones.
inline std::uint64_t order_key(double value) {
  value += 0.0;  // turns -0.0 into 0.0, because the two are equal
  const auto bits = std::bit_cast<std::uint64_t>(value);
  return (bits & kSignBit) != 0 ? ~bits : bits | kSignBit;
}

// Keys for a whole column. Text uses its position in the sorted dictionary. Missing rows get the
// key of a zero, so callers have to handle them separately.
class OrderKeys {
 public:
  explicit OrderKeys(const Column& column) : column_(column) {
    if (column.type() == DataType::String) ranks_ = column.dictionary().ranks();
    if (ranks_.empty()) ranks_.push_back(0);
  }

  std::uint64_t operator[](std::size_t row) const {
    switch (column_.type()) {
      case DataType::Int64:
        return order_key(column_.ints()[row]);
      case DataType::Float64:
        return order_key(column_.doubles()[row]);
      default:
        return ranks_[column_.codes()[row]];
    }
  }

 private:
  const Column& column_;
  std::vector<StringDictionary::Code> ranks_;
};

}  // namespace fde
