// Ports 514-515 (sasrt-nx's 2026-12-03 hand-off): render/stream_cache_math.h.
//  - KickRangeOffset (sasrt_renut_kick_stream_copies): a span inside one range gives its offset in the data; a span
//    before the first range, past a range's end, across two ranges or in a gap gives none; a range's last byte and a
//    span ending exactly at its end are inside; an empty list gives none.
//  - EvictTargetBytes (sasrt_stream_cache_evict): an eighth under the cap from above it; an eighth below the cache when
//    it is already under that; never below zero.
//  - CoversHalf (sasrt_whole_no_overlap): half or more covered counts; less does not; ranges that only touch do not;
//    empty ranges do not.
//
// Build: clang++ -std=c++20 -O2 -static -I app/src tools/tests/stream_cache_math_test.cpp -o scm && ./scm (exit 0: all pass)
#include "renut_engine/gpu/render/stream_cache_math.h"

#include <cstdio>

using renut::gpu::CoversHalf;
using renut::gpu::EvictTargetBytes;
using renut::gpu::KickRange;
using renut::gpu::KickRangeOffset;

namespace {

int failures = 0;

void Check(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++failures;
  }
}

}  // namespace

int main() {
  // Three ranges: [0x1000, 0x3000) at 0, [0x5000, 0x6000) at 0x2000, [0x6000, 0x8000) at 0x3000 (touching the second).
  const KickRange r[3] = {{0x1000, 0x2000, 0}, {0x5000, 0x1000, 0x2000}, {0x6000, 0x2000, 0x3000}};
  Check(KickRangeOffset(r, 3, 0x1000, 16) == 0, "first byte of the first range");
  Check(KickRangeOffset(r, 3, 0x1800, 0x100) == 0x800, "inside the first range");
  Check(KickRangeOffset(r, 3, 0x2FFF, 1) == 0x1FFF, "last byte of the first range");
  Check(KickRangeOffset(r, 3, 0x2000, 0x1000) == 0x1000, "span ending at the first range's end");
  Check(KickRangeOffset(r, 3, 0x2000, 0x1001) == SIZE_MAX, "span one byte past the first range");
  Check(KickRangeOffset(r, 3, 0x0FFF, 1) == SIZE_MAX, "before the first range");
  Check(KickRangeOffset(r, 3, 0x3000, 1) == SIZE_MAX, "in the gap after the first range");
  Check(KickRangeOffset(r, 3, 0x4FFF, 2) == SIZE_MAX, "across the gap into the second range");
  Check(KickRangeOffset(r, 3, 0x5800, 0x400) == 0x2800, "inside the second range");
  Check(KickRangeOffset(r, 3, 0x5800, 0x1000) == SIZE_MAX, "across two touching ranges (separate copies)");
  Check(KickRangeOffset(r, 3, 0x6000, 0x2000) == 0x3000, "the whole third range");
  Check(KickRangeOffset(r, 3, 0x8000, 1) == SIZE_MAX, "past the last range");
  Check(KickRangeOffset(r, 3, 0xFFFFFFFFu, 1) == SIZE_MAX, "the top address");
  Check(KickRangeOffset(nullptr, 0, 0x1000, 1) == SIZE_MAX, "no ranges");
  Check(KickRangeOffset(r, 0, 0x1000, 1) == SIZE_MAX, "an empty list");

  const uint64_t MB = uint64_t(1) << 20, cap = 256 * MB;
  Check(EvictTargetBytes(300 * MB, cap) == 224 * MB, "over the cap: an eighth under it");
  Check(EvictTargetBytes(240 * MB, cap) == 224 * MB, "between the target and the cap: the target");
  Check(EvictTargetBytes(224 * MB, cap) == 192 * MB, "at the target: an eighth of the cap below the cache");
  Check(EvictTargetBytes(100 * MB, cap) == 68 * MB, "well under: an eighth of the cap below the cache");
  Check(EvictTargetBytes(20 * MB, cap) == 0, "under an eighth of the cap: zero");
  Check(EvictTargetBytes(0, cap) == 0, "an empty cache: zero");
  Check(EvictTargetBytes(5, 0) == 0, "a zero cap: zero");

  Check(CoversHalf(100, 200, 100, 200), "the same range");
  Check(CoversHalf(100, 200, 150, 400), "exactly half (the top)");
  Check(CoversHalf(100, 200, 0, 150), "exactly half (the bottom)");
  Check(!CoversHalf(100, 200, 151, 400), "just under half");
  Check(CoversHalf(100, 200, 120, 180), "a middle part over half");
  Check(!CoversHalf(100, 200, 200, 300), "touching only, above");
  Check(!CoversHalf(100, 200, 0, 100), "touching only, below");
  Check(CoversHalf(100, 101, 100, 101), "a one-byte range covered");
  Check(!CoversHalf(100, 100, 0, 1000), "an empty range");
  Check(!CoversHalf(100, 200, 150, 150), "an empty live range");

  if (failures)
    return 1;
  std::printf("stream_cache_math: all pass\n");
  return 0;
}
