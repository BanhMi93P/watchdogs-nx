#pragma once

#include <cstdint>

namespace rex::system::util {

template <typename Entry>
[[gnu::always_inline]] inline bool FindFreeObjectSlot(const Entry* table,
                                                      uint32_t capacity,
                                                      uint32_t& scan_from,
                                                      uint32_t* out_slot) {
  if (capacity <= 1u || !table) {
    return false;
  }
  uint32_t slot = scan_from;
  if (slot == 0u || slot >= capacity) {
    slot = 1u;
  }
  uint32_t remaining = capacity - 1u;
  while (remaining--) {
    if (!table[slot].object) {
      *out_slot = slot;
      scan_from = (slot + 1u < capacity) ? (slot + 1u) : 1u;
      return true;
    }
    if (++slot >= capacity) {
      slot = 1u;
    }
  }
  return false;
}

[[gnu::always_inline]] inline void NoteFreedObjectSlot(uint32_t slot, uint32_t& scan_from) {
  if (slot > 0u && slot < scan_from) {
    scan_from = slot;
  }
}

}  // namespace rex::system::util
