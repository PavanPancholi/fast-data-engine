#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fde {

// One bit per row, used to mark missing values. A vector<bool> would also store bits, but it does
// not expose the 64-bit words, which we need for counting and for safe parallel writes.
class Bitmap {
 public:
  static constexpr std::size_t kBitsPerWord = 64;

  Bitmap() = default;
  explicit Bitmap(std::size_t size)
      : words_((size + kBitsPerWord - 1) / kBitsPerWord), size_(size) {}

  std::size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }

  bool test(std::size_t i) const { return (words_[i / kBitsPerWord] >> (i % kBitsPerWord)) & 1U; }

  // Two threads may call set() at the same time only if their rows fall in different words. The
  // engine guarantees this by splitting work at multiples of 64 rows.
  void set(std::size_t i) { words_[i / kBitsPerWord] |= std::uint64_t{1} << (i % kBitsPerWord); }

  void push_back(bool value) {
    if (size_ % kBitsPerWord == 0) words_.push_back(0);
    if (value) words_[size_ / kBitsPerWord] |= std::uint64_t{1} << (size_ % kBitsPerWord);
    ++size_;
  }

  std::size_t count() const {
    std::size_t total = 0;
    for (const std::uint64_t word : words_) total += static_cast<std::size_t>(std::popcount(word));
    return total;
  }

  // Calls visit(i) for every set bit. Skips empty words, so it is cheap when few bits are set.
  template <typename Visitor>
  void for_each_set(Visitor visit) const {
    for (std::size_t w = 0; w < words_.size(); ++w) {
      for (std::uint64_t word = words_[w]; word != 0; word &= word - 1) {
        visit(w * kBitsPerWord + static_cast<std::size_t>(std::countr_zero(word)));
      }
    }
  }

  std::size_t memory_bytes() const { return words_.capacity() * sizeof(std::uint64_t); }

 private:
  std::vector<std::uint64_t> words_;
  std::size_t size_ = 0;
};

}  // namespace fde
