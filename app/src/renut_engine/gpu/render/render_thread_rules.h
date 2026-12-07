#pragma once
#include <cstdint>

namespace renut::gpu {

struct ConstCompareRate {
  uint32_t seen = 0, same = 0, tick = 0;
  bool skip = false;
};
inline bool ConstCompareSkip(ConstCompareRate &r) {
  return r.skip && (++r.tick & 31u) != 0;
}
inline void ConstCompareNote(ConstCompareRate &r, bool same) {
  ++r.seen;
  r.same += same ? 1u : 0u;
  if (r.seen >= 1024u) {
    r.skip = r.same * 10u < r.seen;
    r.seen = r.same = 0;
  }
}

inline bool MeshFillOther(bool first_free, bool other_free, uint64_t first_proven, uint64_t other_proven) {
  return !first_free && (other_free || other_proven < first_proven);
}

}  // namespace renut::gpu
