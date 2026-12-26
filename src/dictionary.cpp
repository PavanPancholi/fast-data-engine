#include "fde/dictionary.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <numeric>

#include "fde/error.hpp"

namespace fde {
namespace {

constexpr StringDictionary::Code kEmptySlot = std::numeric_limits<StringDictionary::Code>::max();
constexpr std::size_t kInitialSlots = 64;

std::uint32_t hash_text(std::string_view text) {
  const std::uint64_t hash = std::hash<std::string_view>{}(text);
  return static_cast<std::uint32_t>(hash ^ (hash >> 32));
}

}  // namespace

StringDictionary::StringDictionary() : offsets_{0}, slots_(kInitialSlots, kEmptySlot) {}

// Returns the slot holding `text`, or the empty slot where it belongs. The table is never more than
// half full, so an empty slot always exists and the loop ends.
std::size_t StringDictionary::find_slot(std::string_view text, std::uint32_t hash) const {
  const std::size_t mask = slots_.size() - 1;
  std::size_t slot = hash & mask;
  while (slots_[slot] != kEmptySlot) {
    const Code code = slots_[slot];
    if (hashes_[code] == hash && at(code) == text) break;
    slot = (slot + 1) & mask;
  }
  return slot;
}

StringDictionary::Code StringDictionary::intern(std::string_view text) {
  return intern_hashed(text, hash_text(text));
}

StringDictionary::Code StringDictionary::intern_hashed(std::string_view text, std::uint32_t hash) {
  const std::size_t slot = find_slot(text, hash);
  if (slots_[slot] != kEmptySlot) return slots_[slot];

  if (size() >= kEmptySlot) throw Error("a text column has more than 4 billion distinct values");
  const auto code = static_cast<Code>(size());
  characters_.append(text);
  offsets_.push_back(characters_.size());
  hashes_.push_back(hash);
  slots_[slot] = code;
  if (size() * 2 > slots_.size()) grow();
  return code;
}

std::optional<StringDictionary::Code> StringDictionary::find(std::string_view text) const {
  const Code code = slots_[find_slot(text, hash_text(text))];
  if (code == kEmptySlot) return std::nullopt;
  return code;
}

void StringDictionary::grow() {
  slots_.assign(slots_.size() * 2, kEmptySlot);
  const std::size_t mask = slots_.size() - 1;
  for (std::size_t code = 0; code < size(); ++code) {
    std::size_t slot = hashes_[code] & mask;
    while (slots_[slot] != kEmptySlot) slot = (slot + 1) & mask;
    slots_[slot] = static_cast<Code>(code);
  }
}

std::vector<StringDictionary::Code> StringDictionary::merge(const StringDictionary& other) {
  std::vector<Code> translation(other.size());
  for (std::size_t code = 0; code < other.size(); ++code) {
    translation[code] = intern_hashed(other.at(static_cast<Code>(code)), other.hashes_[code]);
  }
  return translation;
}

std::vector<StringDictionary::Code> StringDictionary::ranks() const {
  std::vector<Code> sorted(size());
  std::iota(sorted.begin(), sorted.end(), Code{0});
  std::sort(sorted.begin(), sorted.end(), [this](Code a, Code b) { return at(a) < at(b); });
  std::vector<Code> ranks(size());
  for (std::size_t position = 0; position < sorted.size(); ++position) {
    ranks[sorted[position]] = static_cast<Code>(position);
  }
  return ranks;
}

std::size_t StringDictionary::memory_bytes() const {
  return characters_.capacity() + offsets_.capacity() * sizeof(std::uint64_t) +
         hashes_.capacity() * sizeof(std::uint32_t) + slots_.capacity() * sizeof(Code);
}

}  // namespace fde
