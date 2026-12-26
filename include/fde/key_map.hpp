#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace fde {

// Hash table that numbers distinct 64-bit keys 0, 1, 2, ... in order of first appearance.
//
// It uses open addressing with linear probing: all slots sit in one array, and a collision moves on
// to the next slot. A lookup usually touches a single cache line, whereas std::unordered_map
// follows a pointer to a separately allocated node for every key.
class KeyMap {
 public:
  using Id = std::uint32_t;

  KeyMap() : slots_(kInitialSlots) {}

  Id id_for(std::uint64_t key) {
    Slot& slot = slots_[find_slot(key)];
    if (slot.id != kEmpty) return slot.id;
    const auto id = static_cast<Id>(keys_.size());
    slot = {key, id};
    keys_.push_back(key);
    if (keys_.size() * 2 > slots_.size()) grow();
    return id;
  }

  std::optional<Id> find(std::uint64_t key) const {
    const Slot& slot = slots_[find_slot(key)];
    if (slot.id == kEmpty) return std::nullopt;
    return slot.id;
  }

  std::size_t size() const { return keys_.size(); }

 private:
  static constexpr Id kEmpty = std::numeric_limits<Id>::max();
  static constexpr std::size_t kInitialSlots = 64;

  struct Slot {
    std::uint64_t key = 0;
    Id id = kEmpty;
  };

  // The splitmix64 finalizer. Real keys are often sequential or multiples of a power of two; this
  // spreads them so they do not pile up in neighbouring slots.
  static std::uint64_t mix(std::uint64_t x) {
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
  }

  // At most half of the slots are used, so the loop always reaches an empty one.
  std::size_t find_slot(std::uint64_t key) const {
    const std::size_t mask = slots_.size() - 1;
    std::size_t slot = mix(key) & mask;
    while (slots_[slot].id != kEmpty && slots_[slot].key != key) slot = (slot + 1) & mask;
    return slot;
  }

  void grow() {
    slots_.assign(slots_.size() * 2, Slot{});
    for (std::size_t id = 0; id < keys_.size(); ++id) {
      slots_[find_slot(keys_[id])] = {keys_[id], static_cast<Id>(id)};
    }
  }

  std::vector<Slot> slots_;  // size is always a power of two
  std::vector<std::uint64_t> keys_;
};

}  // namespace fde
