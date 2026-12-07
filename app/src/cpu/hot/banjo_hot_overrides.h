#pragma once
// Wave 38 hand-written custom overrides for hot bulk-localized Watch Dogs functions.
// Included inside app/src/cpu/banjo_hot_prelude.h right after cpu/hot/banjo_hand_natives.h.
// Each shard only compiles the specializations whose n_<ID>::Native exists in that shard's .inc.

namespace banjo::hot {
namespace w38_detail {

[[gnu::always_inline]] inline uint32_t LoadBe32Atomic(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(
      __atomic_load_n(reinterpret_cast<const uint32_t*>(Raw(const_cast<uint8_t*>(base), va)), __ATOMIC_ACQUIRE));
}

[[gnu::always_inline]] inline uint64_t LoadBe64Atomic(const uint8_t* base, uint32_t va) {
  return __builtin_bswap64(
      __atomic_load_n(reinterpret_cast<const uint64_t*>(Raw(const_cast<uint8_t*>(base), va)), __ATOMIC_ACQUIRE));
}

[[gnu::always_inline]] inline bool CasBe32(uint8_t* base, uint32_t va, uint32_t expected, uint32_t desired) {
  uint32_t exp_be = __builtin_bswap32(expected);
  const uint32_t des_be = __builtin_bswap32(desired);
  if (__atomic_compare_exchange_n(reinterpret_cast<uint32_t*>(Raw(base, va)), &exp_be, des_be, false, __ATOMIC_ACQ_REL,
                                  __ATOMIC_RELAXED)) {
    Card(base, va, 4u);
    return true;
  }
  return false;
}

[[gnu::always_inline]] inline bool CasBe64(uint8_t* base, uint32_t va, uint64_t expected, uint64_t desired) {
  uint64_t exp_be = __builtin_bswap64(expected);
  const uint64_t des_be = __builtin_bswap64(desired);
  if (__atomic_compare_exchange_n(reinterpret_cast<uint64_t*>(Raw(base, va)), &exp_be, des_be, false, __ATOMIC_ACQ_REL,
                                  __ATOMIC_RELAXED)) {
    Card(base, va, 8u);
    return true;
  }
  return false;
}

// Page-chunked ASCII _stricmp == 0 helper matching XDK sub_838CB050 semantics.
[[gnu::always_inline]] inline bool AsciiStricmpEqual(uint8_t* base, uint32_t a, uint32_t b, bool& ok) {
  for (;;) {
    const uint32_t rem_a = 4096u - (a & 4095u);
    const uint32_t rem_b = 4096u - (b & 4095u);
    const uint32_t chunk = rem_a < rem_b ? rem_a : rem_b;
    const uint8_t* pa = Raw(base, a);
    const uint8_t* pb = Raw(base, b);
    for (uint32_t i = 0; i < chunk; ++i) {
      uint8_t c1 = pa[i];
      uint8_t c2 = pb[i];
      if (c2 == 0u) return c1 == 0u;
      if (c1 != c2) {
        if (c2 >= 'A' && c2 <= 'Z') c2 = uint8_t(c2 | 32u);
        if (c1 >= 'A' && c1 <= 'Z') c1 = uint8_t(c1 | 32u);
        if (c1 != c2) return false;
      }
    }
    if (uint64_t(a) + chunk > 0xFFFFFFFFull || uint64_t(b) + chunk > 0xFFFFFFFFull) [[unlikely]] {
      ok = false;
      return false;
    }
    a += chunk;
    b += chunk;
  }
}

[[gnu::always_inline]] inline bool GuardRejectsAtomic() {
#if BANJO_HOT_GUARD_FORMS
  return InGuardAttempt();
#else
  return false;
#endif
}

}  // namespace w38_detail

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 1
namespace n_82531F48 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82531F48

// sub_82531F48: stores {0, bswap32(Load32(*(r4+8)))} at *r3 (equivalent to writing little-endian bytes of *(u32*)*(r4+8)).
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82531F48::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t out = ctx.r3.u32;
  const uint32_t src_obj = ctx.r4.u32;
  if (!::banjo::hand::detail::Straight(out, 8u) || !::banjo::hand::detail::Straight(src_obj + 8u, 4u)) [[unlikely]] {
    return false;
  }
  const uint32_t p = ::banjo::hand::wd_detail::Load32(base, src_obj + 8u);
  if (!::banjo::hand::detail::Straight(p, 4u)) [[unlikely]] {
    return false;
  }
  uint32_t raw_le = 0;
  std::memcpy(&raw_le, Raw(base, p), 4);
  ::banjo::hand::wd_detail::Store32(base, out, 0u);
  ::banjo::hand::wd_detail::Store32(base, out + 4u, raw_le);
  Card(base, out, 8u);
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 1

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 2
namespace n_824FC570 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_824FC570
namespace n_836DB8C8 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_836DB8C8

// sub_824FC570 (Rank #15): linear _stricmp scan over {entries[+16], count[+12], *str_pool[+28]} with hoisted pointers
// and 1st-character fast reject.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_824FC570::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t tbl = ctx.r3.u32;
  const uint32_t key_va = ctx.r4.u32;
  if (!::banjo::hand::detail::Straight(tbl, 32u) || !::banjo::hand::detail::Straight(key_va, 1u)) [[unlikely]] {
    return false;
  }
  const uint32_t count = ::banjo::hand::wd_detail::Load32(base, tbl + 12u);
  if (count == 0u) {
    ctx.r3.s64 = -1;
    return true;
  }
  const uint32_t entries_va = ::banjo::hand::wd_detail::Load32(base, tbl + 16u);
  const uint32_t pool_ptr_va = ::banjo::hand::wd_detail::Load32(base, tbl + 28u);
  if (count > 0x10000000u || !::banjo::hand::detail::Straight(entries_va, count * 8u) ||
      !::banjo::hand::detail::Straight(pool_ptr_va, 4u)) [[unlikely]] {
    return false;
  }
  const uint32_t pool_va = ::banjo::hand::wd_detail::Load32(base, pool_ptr_va);
  const uint8_t k0 = *Raw(base, key_va);
  const uint8_t k0_lo = (k0 >= 'A' && k0 <= 'Z') ? uint8_t(k0 | 32u) : k0;
  const uint8_t* entries_p = Raw(base, entries_va);
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t be_word = 0;
    std::memcpy(&be_word, entries_p + size_t(i) * 8u, 4);
    const uint32_t word = __builtin_bswap32(be_word);
    const int32_t off = int32_t(word << 8) >> 8;
    const uint32_t str_va = pool_va + uint32_t(off);
    if (!::banjo::hand::detail::Straight(str_va, 1u)) [[unlikely]] {
      return false;
    }
    const uint8_t s0 = *Raw(base, str_va);
    if (s0 != k0) {
      const uint8_t s0_lo = (s0 >= 'A' && s0 <= 'Z') ? uint8_t(s0 | 32u) : s0;
      if (s0_lo != k0_lo) continue;
    }
    if (k0 == 0u && s0 == 0u) {
      ctx.r3.u64 = i;
      return true;
    }
    bool ok = true;
    if (w38_detail::AsciiStricmpEqual(base, key_va, str_va, ok)) {
      ctx.r3.u64 = i;
      return true;
    }
    if (!ok) [[unlikely]] {
      return false;
    }
  }
  ctx.r3.s64 = -1;
  return true;
}

// sub_836DB8C8 (Rank #117): intrusive list linear search matching 64-bit key at *(node + 8), advancing *iter.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_836DB8C8::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t out_va = ctx.r3.u32;
  const uint32_t iter_va = ctx.r4.u32;
  const uint32_t end_va = ctx.r5.u32;
  const uint32_t key_va = ctx.r6.u32;
  if (!::banjo::hand::detail::Straight(out_va, 4u) || !::banjo::hand::detail::Straight(iter_va, 4u) ||
      !::banjo::hand::detail::Straight(end_va, 4u) || !::banjo::hand::detail::Straight(key_va, 8u)) [[unlikely]] {
    return false;
  }
  if (iter_va == end_va || ::banjo::hand::wd_detail::Overlap(iter_va, 4u, key_va, 8u)) [[unlikely]] {
    return false;
  }
  const uint32_t end_node = ::banjo::hand::wd_detail::Load32(base, end_va);
  uint32_t cur = ::banjo::hand::wd_detail::Load32(base, iter_va);
  const uint32_t start_cur = cur;
  if (cur != end_node) {
    const uint64_t key = ::banjo::hand::wd_detail::Load64(base, key_va);
    uint32_t steps = 0;
    while (cur != end_node) {
      if (++steps > 1000000u || !::banjo::hand::detail::Straight(cur, 16u) ||
          ::banjo::hand::wd_detail::Overlap(iter_va, 4u, cur, 16u)) [[unlikely]] {
        if (cur != start_cur) {
          ::banjo::hand::wd_detail::Store32(base, iter_va, cur);
          Card(base, iter_va, 4u);
        }
        return false;
      }
      if (::banjo::hand::wd_detail::Load64(base, cur + 8u) == key) break;
      cur = ::banjo::hand::wd_detail::Load32(base, cur + 4u);
    }
    if (cur != start_cur) {
      ::banjo::hand::wd_detail::Store32(base, iter_va, cur);
      Card(base, iter_va, 4u);
    }
  }
  ::banjo::hand::wd_detail::Store32(base, out_va, cur);
  Card(base, out_va, 4u);
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 2

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 3
namespace n_82414460 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82414460

// sub_82414460 (Rank #63): Disrupt MPMC lock-free ring dequeue with C++ atomics and power-of-2 fast modulo.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82414460::Native>(PPCContext& ctx, uint8_t* base) {
  if (w38_detail::GuardRejectsAtomic()) [[unlikely]] {
    return false;
  }
  const uint32_t q = ctx.r3.u32;
  const uint32_t out_va = ctx.r4.u32;
  if ((q & 3u) != 0u || !::banjo::hand::detail::Straight(q, 16u) || !::banjo::hand::detail::Straight(out_va, 4u))
      [[unlikely]] {
    return false;
  }
  uint32_t tail = w38_detail::LoadBe32Atomic(base, q);
  uint32_t head = w38_detail::LoadBe32Atomic(base, q + 4u);
  uint32_t buf_va = ::banjo::hand::wd_detail::Load32(base, q + 8u);
  uint32_t cap = ::banjo::hand::wd_detail::Load32(base, q + 12u);
  while (head < tail) {
    if (cap == 0u || (buf_va & 7u) != 0u || cap > 0x10000000u ||
        !::banjo::hand::detail::Straight(buf_va, cap * 8u)) [[unlikely]] {
      return false;
    }
    const uint32_t idx = ((cap & (cap - 1u)) == 0u) ? (head & (cap - 1u)) : (head % cap);
    const uint32_t next_seq = ((head + cap) << 1) | 1u;
    const uint64_t next_val = (uint64_t(next_seq) << 32) | uint64_t(next_seq);
    const uint32_t expected_seq = head << 1;
    const uint32_t slot_va = buf_va + (idx << 3);
    const uint64_t entry = w38_detail::LoadBe64Atomic(base, slot_va);
    bool claimed = false;
    if (uint32_t(entry) == expected_seq) {
      claimed = w38_detail::CasBe64(base, slot_va, entry, next_val);
    }
    (void)w38_detail::CasBe32(base, q + 4u, head, head + 1u);
    if (claimed) {
      ::banjo::hand::wd_detail::Store32(base, out_va, uint32_t(entry >> 32));
      Card(base, out_va, 4u);
      ctx.r3.u64 = 1u;
      return true;
    }
    tail = w38_detail::LoadBe32Atomic(base, q);
    head = w38_detail::LoadBe32Atomic(base, q + 4u);
    buf_va = ::banjo::hand::wd_detail::Load32(base, q + 8u);
    cap = ::banjo::hand::wd_detail::Load32(base, q + 12u);
  }
  ctx.r3.u64 = 0u;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 3

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 6
namespace n_832F2B70 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_832F2B70

// sub_832F2B70 (Rank #77): Disrupt 2048-slot lock-free work-stealing ring push without dummy failed CAS writes.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_832F2B70::Native>(PPCContext& ctx, uint8_t* base) {
  if (w38_detail::GuardRejectsAtomic()) [[unlikely]] {
    return false;
  }
  const uint32_t q = ctx.r3.u32;
  const uint32_t ptr = ctx.r4.u32;
  const uint32_t count = ctx.r5.u32;
  const uint32_t clear_flag = ctx.r6.u32;
  if ((q & 7u) != 0u || !::banjo::hand::detail::Straight(q, 8u + 2048u * 8u)) [[unlikely]] {
    return false;
  }
  uint32_t spins = 0;
  for (;;) {
    const uint32_t head = w38_detail::LoadBe32Atomic(base, q);
    const uint32_t tail = w38_detail::LoadBe32Atomic(base, q + 4u);
    const uint64_t tail64 = (tail < head) ? (uint64_t(tail) + 0x100000000ull) : uint64_t(tail);
    if (tail64 >= uint64_t(head) + 2032ull) [[unlikely]] {
      if (++spins > 100u) {
        return false;  // rare full queue: let localized copy call sub_82412C90 yield
      }
#if defined(__aarch64__)
      asm volatile("isb" ::: "memory");
#endif
      continue;
    }
    const uint32_t slot = tail & 0x7FFu;
    const uint32_t expected_gen = (tail >> 11) & 0xFFFFu;
    const uint64_t new_entry = (uint64_t(ptr) << 32) | (uint64_t(count & 0x7FFFu) << 17) |
                               (uint64_t(clear_flag & 1u) << 16) | uint64_t(expected_gen);
    const uint32_t slot_va = q + ((slot + 1u) << 3);
    const bool ok = w38_detail::CasBe64(base, slot_va, uint64_t(expected_gen), new_entry);
    (void)w38_detail::CasBe32(base, q + 4u, tail, tail + 1u);
    if (ok) {
      return true;
    }
  }
}
#endif  // BANJO_HOT_SHARD_ID == 6

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 8
namespace n_8333ED90 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_8333ED90

// sub_8333ED90 (Rank #81): open-addressed Murmur3-finalizer hash table lookup (8-byte {key, val} slots).
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_8333ED90::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t out_va = ctx.r3.u32;
  const uint32_t tbl_va = ctx.r4.u32;
  const uint32_t key = ctx.r5.u32;
  if (key == 0u) [[unlikely]] {
    return false;
  }
  if (!::banjo::hand::detail::Straight(out_va, 8u) || !::banjo::hand::detail::Straight(tbl_va, 24u)) [[unlikely]] {
    return false;
  }
  const uint32_t arr_va = ::banjo::hand::wd_detail::Load32(base, tbl_va + 8u);
  const uint32_t cap = ::banjo::hand::wd_detail::Load32(base, tbl_va + 12u);
  if (cap == 0u || cap > (1u << 26) || !::banjo::hand::detail::Straight(arr_va, cap * 8u)) [[unlikely]] {
    return false;
  }
  uint32_t h = (key >> 16) ^ key;
  h *= 0x85EBCA6Bu;
  h ^= (h >> 13);
  h *= 0xC2B2AE35u;
  h ^= (h >> 16);
  uint32_t cur = h & (cap - 1u);
  const uint8_t* arr_p = Raw(base, arr_va);
  uint32_t found = 0u;
  for (uint32_t steps = 0; steps < cap; ++steps) {
    uint32_t be_k = 0;
    std::memcpy(&be_k, arr_p + size_t(cur) * 8u, 4);
    const uint32_t k = __builtin_bswap32(be_k);
    if (k == key) {
      found = arr_va + (cur << 3);
      break;
    }
    if (k == 0u) {
      found = 0u;
      break;
    }
    if (++cur == cap) cur = 0u;
    if (steps + 1u == cap) [[unlikely]] {
      return false;
    }
  }
  ::banjo::hand::wd_detail::Store32(base, out_va, tbl_va);
  ::banjo::hand::wd_detail::Store32(base, out_va + 4u, found);
  Card(base, out_va, 8u);
  ctx.r3.u64 = out_va;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 8

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 11
namespace n_8241AA60 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_8241AA60

// sub_8241AA60 (Rank #125): binary lower_bound over 16-byte entries keyed by u64 at +0.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_8241AA60::Native>(PPCContext& ctx, uint8_t* base) {
  uint32_t first = ctx.r3.u32;
  const uint32_t last = ctx.r4.u32;
  const uint32_t key_va = ctx.r5.u32;
  int32_t count = int32_t(last - first) >> 4;
  if (count > 0) {
    if (uint32_t(count) > 0x0FFFFFFFu || !::banjo::hand::detail::Straight(key_va, 8u) ||
        !::banjo::hand::detail::Straight(first, uint32_t(count) * 16u)) [[unlikely]] {
      return false;
    }
    const uint64_t key = ::banjo::hand::wd_detail::Load64(base, key_va);
    const uint8_t* base_p = Raw(base, first);
    uint32_t off = 0u;
    while (count > 0) {
      const int32_t half = count >> 1;
      uint64_t be_v = 0;
      std::memcpy(&be_v, base_p + size_t(off + uint32_t(half)) * 16u, 8);
      if (__builtin_bswap64(be_v) < key) {
        off += uint32_t(half) + 1u;
        count = count - half - 1;
      } else {
        count = half;
      }
    }
    first += off * 16u;
  }
  ctx.r3.u64 = first;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 11

}  // namespace banjo::hot
