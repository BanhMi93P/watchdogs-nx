/**
 * @file    gpu/render/stream_cache_math.h
 * @brief   Ports 514-515 (sasrt-nx's 2026-12-03 hand-off): the kick copies' range lookup and the stream cache's room
 *          and overlap rules, apart from draw.cpp so tools/tests/stream_cache_math_test.cpp can check them.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace renut::gpu {

// Port 514 (sasrt_renut_kick_stream_copies): one range of a kick's copies, by guest physical address; 'offset' is where
// its bytes start in the copies' data.
struct KickRange {
  uint32_t physical = 0, size = 0;
  size_t offset = 0;
};

// The offset in the copies' data of [physical, physical + bytes) when one range holds all of it, SIZE_MAX otherwise.
// 'ranges' sorted by physical address, not overlapping (SasrtTakeKickCopies builds them so).
inline size_t KickRangeOffset(const KickRange *ranges, size_t n, uint32_t physical, size_t bytes) {
  if (!ranges || !n)
    return SIZE_MAX;
  // The last range starting at or below 'physical' (upper_bound, then one back).
  size_t lo = 0, hi = n;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (ranges[mid].physical <= physical)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo == 0)
    return SIZE_MAX;
  const KickRange &r = ranges[lo - 1];
  const uint32_t into = physical - r.physical;
  if (into > r.size || bytes > size_t(r.size - into))
    return SIZE_MAX;
  return r.offset + into;
}

// Port 515 (sasrt_stream_cache_evict): what an eviction pass brings the cache down to: an eighth under the cap, or,
// when the cache is already at or under that (a big copy refused), an eighth of the cap below where it is (0 at least).
inline uint64_t EvictTargetBytes(uint64_t cache_bytes, uint64_t cap) {
  const uint64_t eighth = cap / 8;
  const uint64_t under_cap = cap - eighth;
  if (cache_bytes > under_cap)
    return under_cap;
  return cache_bytes > eighth ? cache_bytes - eighth : 0;
}

// Port 515 (sasrt_whole_no_overlap): whether [a_lo, a_hi) covers at least half of [lo, hi) (any overlap when the range
// is a byte long; none when they do not meet or either range is empty).
inline bool CoversHalf(uintptr_t lo, uintptr_t hi, uintptr_t a_lo, uintptr_t a_hi) {
  if (hi <= lo || a_hi <= a_lo)
    return false;
  const uintptr_t a = a_lo > lo ? a_lo : lo, b = a_hi < hi ? a_hi : hi;
  if (b <= a)
    return false;
  return uint64_t(b - a) >= uint64_t(hi - lo) / 2;
}

}  // namespace renut::gpu
