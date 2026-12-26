#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fde {

// The distinct strings of a column. Each one is stored once and identified by a small code.
//
// All characters live in one contiguous buffer. A vector<std::string> would cost 32 bytes per entry
// before storing any text; here an entry costs 8 bytes of offset, a 4-byte hash and its text.
//
// Lookup is an open-addressing hash table with linear probing: `slots_` holds codes, and the cached
// hashes let us skip most string comparisons and rebuild the table without hashing the text again.
class StringDictionary {
 public:
  using Code = std::uint32_t;

  StringDictionary();

  // Returns the code of `text`, adding it if it is new. Codes are 0, 1, 2, ... in insertion order.
  Code intern(std::string_view text);

  std::optional<Code> find(std::string_view text) const;

  std::string_view at(Code code) const {
    return {characters_.data() + offsets_[code], offsets_[code + 1] - offsets_[code]};
  }

  std::size_t size() const { return offsets_.size() - 1; }

  // Adds every entry of `other` and returns the translation table: old code -> code in this one.
  std::vector<Code> merge(const StringDictionary& other);

  // ranks()[code] is the position of that string in sorted order. Sorting rows can then compare
  // small integers instead of strings.
  std::vector<Code> ranks() const;

  std::size_t memory_bytes() const;

 private:
  Code intern_hashed(std::string_view text, std::uint32_t hash);
  std::size_t find_slot(std::string_view text, std::uint32_t hash) const;
  void grow();

  std::string characters_;
  std::vector<std::uint64_t> offsets_;  // entry i is characters_[offsets_[i], offsets_[i + 1])
  std::vector<std::uint32_t> hashes_;
  std::vector<Code> slots_;  // size is always a power of two
};

}  // namespace fde
