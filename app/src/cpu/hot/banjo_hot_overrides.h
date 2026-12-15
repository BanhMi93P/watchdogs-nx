#pragma once
// Wave 38 hand-written custom overrides for hot bulk-localized Watch Dogs functions.
// Included inside app/src/cpu/banjo_hot_prelude.h right after cpu/hot/banjo_hand_natives.h.
// Each shard only compiles the specializations whose n_<ID>::Native exists in that shard's .inc.

#include <cmath>
#include <cstring>

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 0
REX_EXTERN(sub_8254C320);
#endif
#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 2
REX_EXTERN(__imp__KeSetEvent);
REX_EXTERN(__imp__KeWaitForMultipleObjects);
REX_EXTERN(__imp__XAudioSubmitRenderDriverFrame);
#endif

namespace banjo::hot {
namespace w38_detail {

[[gnu::always_inline]] inline uint16_t LoadBe16(uint8_t* base, uint32_t va) {
  uint16_t v = 0;
  std::memcpy(&v, Raw(base, va), 2);
  return __builtin_bswap16(v);
}

[[gnu::always_inline]] inline void StoreBe16(uint8_t* base, uint32_t va, uint16_t v) {
  v = __builtin_bswap16(v);
  std::memcpy(Raw(base, va), &v, 2);
}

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

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 2
namespace n_82542590 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82542590

// sub_82531F48: stores {0, bswap32(Load32(*(r4+8)))} at *r3 (equivalent to writing little-endian bytes of *(u32*)*(r4+8)).
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82542590::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 2

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 5
namespace n_82430308 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82430308

// sub_824202D8: Sphere-vs-Frustum test (6 base planes + extra planes at f+96, count at f+284).
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82430308::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t f_va = ctx.r3.u32;
  const uint32_t s_va = ctx.r4.u32;
  if (!::banjo::hand::detail::Straight(f_va, 288u) || !::banjo::hand::detail::Straight(s_va, 16u)) [[unlikely]] {
    return false;
  }
  const uint32_t extra = ::banjo::hand::wd_detail::Load32(base, f_va + 284u);
  if (extra > 64u || (extra != 0u && !::banjo::hand::detail::Straight(f_va + 96u, extra * 16u))) [[unlikely]] {
    return false;
  }
  ctx.fpscr.disableFlushMode();
  const uint8_t* sp = Raw(base, s_va);
  const float sx = ::banjo::hand::wd_detail::LoadF32(sp);
  const float sy = ::banjo::hand::wd_detail::LoadF32(sp + 4);
  const float sz = ::banjo::hand::wd_detail::LoadF32(sp + 8);
  const float sr = ::banjo::hand::wd_detail::LoadF32(sp + 12);
  const uint8_t* fp = Raw(base, f_va);
  for (uint32_t i = 0; i < 6u; ++i) {
    const uint8_t* pp = fp + size_t(i) * 16u;
    const float px = ::banjo::hand::wd_detail::LoadF32(pp);
    const float py = ::banjo::hand::wd_detail::LoadF32(pp + 4);
    const float pz = ::banjo::hand::wd_detail::LoadF32(pp + 8);
    const float pw = ::banjo::hand::wd_detail::LoadF32(pp + 12);
    const float d = std::fmaf(px, sx, std::fmaf(py, sy, pz * sz)) + pw - sr;
    if (d >= 0.0f) {
      ctx.r3.u64 = 0u;
      return true;
    }
  }
  const uint8_t* ep = fp + 96u;
  for (uint32_t i = 0; i < extra; ++i) {
    const uint8_t* pp = ep + size_t(i) * 16u;
    const float px = ::banjo::hand::wd_detail::LoadF32(pp);
    const float py = ::banjo::hand::wd_detail::LoadF32(pp + 4);
    const float pz = ::banjo::hand::wd_detail::LoadF32(pp + 8);
    const float pw = ::banjo::hand::wd_detail::LoadF32(pp + 12);
    const float d = std::fmaf(pz, sz, std::fmaf(px, sx, py * sy)) + pw - sr;
    if (d >= 0.0f) {
      ctx.r3.u64 = 0u;
      return true;
    }
  }
  ctx.r3.u64 = 1u;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 5

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 6
namespace n_8250C098 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_8250C098

// sub_824FC570 (Rank #15): linear _stricmp scan over {entries[+16], count[+12], *str_pool[+28]} with hoisted pointers
// and 1st-character fast reject.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_8250C098::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 6

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 7
namespace n_837653D8 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_837653D8

// sub_836DB8C8 (Rank #117): intrusive list linear search matching 64-bit key at *(node + 8), advancing *iter.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_837653D8::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 7

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 6
namespace n_82424498 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82424498

// sub_82414460 (Rank #63): Disrupt MPMC lock-free ring dequeue with C++ atomics and power-of-2 fast modulo.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82424498::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 6

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 3
namespace n_82423BC8 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82423BC8

// sub_82413B98 (Rank #23): Disrupt job queue selector (inlines sub_82412CC8 comparison).
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82423BC8::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t mgr = ctx.r3.u32;
  const uint32_t pref = ctx.r4.u32;
  const uint32_t widx = ctx.r5.u32;
  if (!::banjo::hand::detail::Straight(mgr, 24u)) [[unlikely]] {
    return false;
  }
  const uint32_t count = ::banjo::hand::wd_detail::Load32(base, mgr + 20u);
  if (count == 0u) {
    ctx.r3.u64 = 0u;
    return true;
  }
  if (count > 256u || !::banjo::hand::detail::Straight(mgr + 24u, count * 4u)) [[unlikely]] {
    return false;
  }
  uint32_t best = 0u;
  uint8_t best_prio = 0u;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t q = ::banjo::hand::wd_detail::Load32(base, mgr + 24u + i * 4u);
    if (!::banjo::hand::detail::Straight(q, 2112u)) [[unlikely]] {
      return false;
    }
    const uint32_t ptbl = ::banjo::hand::wd_detail::Load32(base, q + 2096u);
    if (!::banjo::hand::detail::Straight(ptbl + widx, 1u)) [[unlikely]] {
      return false;
    }
    const uint8_t q_prio = *Raw(base, ptbl + widx);
    if (q_prio == 0u) continue;
    const uint16_t q_active = w38_detail::LoadBe16(base, q + 2108u);
    const uint8_t q_hard = *Raw(base, q + 2111u);
    if (q != pref && q_active >= q_hard) continue;
    if (::banjo::hand::wd_detail::Load32(base, q + 2104u) == 0u) continue;
    if (best == 0u) {
      best = q;
      best_prio = q_prio;
      continue;
    }
    if (q_prio != best_prio) {
      if (q_prio < best_prio) {
        best = q;
        best_prio = q_prio;
      }
      continue;
    }
    const bool q_under = q_active < *Raw(base, q + 2110u);
    const uint16_t b_active = w38_detail::LoadBe16(base, best + 2108u);
    const bool b_under = b_active < *Raw(base, best + 2110u);
    if (q_under != b_under) {
      if (q_under) {
        best = q;
        best_prio = q_prio;
      }
    } else if (q_active != b_active) {
      if (q_active < b_active) {
        best = q;
        best_prio = q_prio;
      }
    } else if (q == pref || best != pref) {
      best = q;
      best_prio = q_prio;
    }
  }
  ctx.r3.u64 = best;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 3

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 3
namespace n_83374F68 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_83374F68

// sub_832F2B70 (Rank #77): Disrupt 2048-slot lock-free work-stealing ring push without dummy failed CAS writes.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_83374F68::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 3

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 6
namespace n_833B4930 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_833B4930

// sub_8333ED90 (Rank #81): open-addressed Murmur3-finalizer hash table lookup (8-byte {key, val} slots).
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_833B4930::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 6

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 2
namespace n_839C8420 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_839C8420

// sub_8393D190 (Rank #34): XAudio2 256x6 float transpose + ring submit + spin count.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_839C8420::Native>(PPCContext& ctx, uint8_t* base) {
  if (w38_detail::GuardRejectsAtomic()) [[unlikely]] {
    return false;
  }
  const uint32_t obj = ctx.r3.u32;
  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t frame = r1_orig - 1920u;
  if ((obj & 7u) != 0u || !::banjo::hand::detail::Straight(obj, 112u) ||
      !::banjo::hand::detail::Straight(frame, 1920u)) [[unlikely]] {
    return false;
  }
  const uint64_t saved_lr = ctx.lr;
  const PPCRegister saved_r29 = ctx.r29;
  const PPCRegister saved_r30 = ctx.r30;
  const PPCRegister saved_r31 = ctx.r31;

  ::banjo::hand::wd_detail::Store64(base, r1_orig - 32u, saved_r29.u64);
  ::banjo::hand::wd_detail::Store64(base, r1_orig - 24u, saved_r30.u64);
  ::banjo::hand::wd_detail::Store64(base, r1_orig - 16u, saved_r31.u64);
  ::banjo::hand::wd_detail::Store32(base, r1_orig - 8u, uint32_t(saved_lr));
  ::banjo::hand::wd_detail::Store32(base, frame, r1_orig);
  Card(base, frame, 4u);
  Card(base, r1_orig - 32u, 28u);

  ctx.r1.u32 = frame;
  ctx.r29.u64 = obj + 88u;
  ctx.r31.u64 = obj;
  if (int64_t(::banjo::hand::wd_detail::Load64(base, obj + 88u)) > 0) {
    ctx.r3.u64 = ::banjo::hand::wd_detail::Load32(base, obj + 76u);
    ctx.r4.s64 = 1;
    ctx.r5.s64 = 0;
    ctx.lr = 0x839C8450u;
    __imp__KeSetEvent(ctx, base);
  }
  const uint32_t ev0 = ::banjo::hand::wd_detail::Load32(base, obj + 84u);
  const uint32_t ev1 = ::banjo::hand::wd_detail::Load32(base, obj + 80u);
  ::banjo::hand::wd_detail::Store32(base, frame + 80u, ev0);
  ::banjo::hand::wd_detail::Store32(base, frame + 84u, ev1);
  ::banjo::hand::wd_detail::Store32(base, frame + 96u, ev0);
  ::banjo::hand::wd_detail::Store32(base, frame + 100u, ev1);
  Card(base, frame + 80u, 24u);

  ctx.r30.u64 = frame + 96u;
  ctx.r3.s64 = 2;
  ctx.r4.u64 = frame + 96u;
  ctx.r5.s64 = 1;
  ctx.r6.s64 = 3;
  ctx.r7.s64 = 1;
  ctx.r8.s64 = 0;
  ctx.r9.s64 = 0;
  ctx.r10.u64 = frame + 352u;
  ctx.lr = 0x839C849Cu;
  __imp__KeWaitForMultipleObjects(ctx, base);

  if (ctx.r3.u32 == 1u) {
    constexpr uint32_t dst_base = 0x8417AA90u;  // TU4 sub_839C8420: lis -31720 + addi -21872
    const uint32_t src_base = ::banjo::hand::wd_detail::Load32(base, obj + 60u);
    if (::banjo::hand::detail::Straight(src_base, 6144u) &&
        ::banjo::hand::detail::Straight(dst_base, 6144u)) [[likely]] {
      const uint32_t* src_u32 = reinterpret_cast<const uint32_t*>(Raw(base, src_base));
      uint32_t* dst_u32 = reinterpret_cast<uint32_t*>(Raw(base, dst_base));
      uint32_t j = 0u;
#if defined(__aarch64__)
      uint32_t* const d0 = dst_u32 + 0u * 256u;
      uint32_t* const d1 = dst_u32 + 1u * 256u;
      uint32_t* const d2 = dst_u32 + 2u * 256u;
      uint32_t* const d3 = dst_u32 + 3u * 256u;
      uint32_t* const d4 = dst_u32 + 4u * 256u;
      uint32_t* const d5 = dst_u32 + 5u * 256u;
      for (; j < 256u; j += 4u) {
        const uint32_t* s6 = src_u32 + j * 6u;
        const uint32x4_t q0 = vld1q_u32(s6 + 0u);
        const uint32x4_t q1 = vld1q_u32(s6 + 4u);
        const uint32x4_t q2 = vld1q_u32(s6 + 8u);
        const uint32x4_t q3 = vld1q_u32(s6 + 12u);
        const uint32x4_t q4 = vld1q_u32(s6 + 16u);
        const uint32x4_t q5 = vld1q_u32(s6 + 20u);
        const uint32x4_t t01_lo = vcombine_u32(vget_low_u32(q0), vget_high_u32(q1));
        const uint32x4_t t23_lo = vcombine_u32(vget_high_u32(q0), vget_low_u32(q2));
        const uint32x4_t t45_lo = vcombine_u32(vget_low_u32(q1), vget_high_u32(q2));
        const uint32x4_t t01_hi = vcombine_u32(vget_low_u32(q3), vget_high_u32(q4));
        const uint32x4_t t23_hi = vcombine_u32(vget_high_u32(q3), vget_low_u32(q5));
        const uint32x4_t t45_hi = vcombine_u32(vget_low_u32(q4), vget_high_u32(q5));
        vst1q_u32(d0 + j, ::banjo::hand::wd_detail::CopyFloat32BitsAny4(vuzp1q_u32(t01_lo, t01_hi)));
        vst1q_u32(d1 + j, ::banjo::hand::wd_detail::CopyFloat32BitsAny4(vuzp2q_u32(t01_lo, t01_hi)));
        vst1q_u32(d2 + j, ::banjo::hand::wd_detail::CopyFloat32BitsAny4(vuzp1q_u32(t23_lo, t23_hi)));
        vst1q_u32(d3 + j, ::banjo::hand::wd_detail::CopyFloat32BitsAny4(vuzp2q_u32(t23_lo, t23_hi)));
        vst1q_u32(d4 + j, ::banjo::hand::wd_detail::CopyFloat32BitsAny4(vuzp1q_u32(t45_lo, t45_hi)));
        vst1q_u32(d5 + j, ::banjo::hand::wd_detail::CopyFloat32BitsAny4(vuzp2q_u32(t45_lo, t45_hi)));
      }
#else
      for (; j < 256u; ++j) {
        for (uint32_t c = 0u; c < 6u; ++c) {
          dst_u32[c * 256u + j] = ::banjo::hand::wd_detail::CopyFloat32BitsAny(src_u32[j * 6u + c]);
        }
      }
#endif
      Card(base, dst_base, 6144u);
    } else {
      for (uint32_t i = 0; i < 256u; ++i) {
        for (uint32_t c = 0; c < 6u; ++c) {
          uint32_t raw_be = 0;
          std::memcpy(&raw_be, Raw(base, src_base + i * 24u + c * 4u), 4);
          raw_be = ::banjo::hand::wd_detail::CopyFloat32BitsAny(raw_be);
          const uint32_t dst_ea = dst_base + c * 1024u + i * 4u;
          std::memcpy(Raw(base, dst_ea), &raw_be, 4);
          Card(base, dst_ea, 4u);
        }
      }
    }

    constexpr uint32_t cnt_va = 0x84083D98u;  // TU4 sub_839C81D8: lis -31736 + addi 15768
    if ((cnt_va & 3u) == 0u && ::banjo::hand::detail::Straight(cnt_va, 4u) &&
        ::banjo::hand::wd_detail::Load32(base, cnt_va) != 6144u) {
      uint32_t old = 0u;
      for (;;) {
        old = w38_detail::LoadBe32Atomic(base, cnt_va);
        if (w38_detail::CasBe32(base, cnt_va, old, old + 6144u)) {
          break;
        }
      }
      if (old == 0u) {
        const uint32_t val =
            ::banjo::hand::wd_detail::Load32(base, 0x84207404u);  // TU4 sub_839C81D8: lis -31712 + lwz 29700
        ::banjo::hand::wd_detail::Store32(base, obj + 100u, val);
        Card(base, obj + 100u, 4u);
      } else {
        const uint32_t prev = ::banjo::hand::wd_detail::Load32(base, obj + 100u);
        const uint32_t run = (old - prev == 6144u) ? (::banjo::hand::wd_detail::Load32(base, obj + 104u) + 1u) : 1u;
        ::banjo::hand::wd_detail::Store32(base, obj + 104u, run);
        ::banjo::hand::wd_detail::Store32(base, obj + 100u, old);
        Card(base, obj + 100u, 8u);
        if (run <= 14u && ::banjo::hand::detail::Straight(old, 6144u) &&
            ::banjo::hand::detail::Straight(dst_base, 6144u)) {
          std::memcpy(Raw(base, old), Raw(base, dst_base), 6144u);
          Card(base, old, 6144u);
          std::atomic_thread_fence(std::memory_order_release);
        }
      }
    }

    ctx.r30.u64 = dst_base;
    ctx.r3.u64 = ::banjo::hand::wd_detail::Load32(base, obj + 68u);
    ctx.r4.u64 = dst_base;
    ctx.lr = 0x839C8504u;
    __imp__XAudioSubmitRenderDriverFrame(ctx, base);

    for (;;) {
      const uint64_t cur = w38_detail::LoadBe64Atomic(base, obj + 88u);
      if (w38_detail::CasBe64(base, obj + 88u, cur, cur + 1ull)) {
        break;
      }
    }
  }

  ctx.r1.u32 = r1_orig;
  ctx.r29 = saved_r29;
  ctx.r30 = saved_r30;
  ctx.r31 = saved_r31;
  ctx.lr = saved_lr;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 2

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 6
namespace n_83985098 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_83985098

// sub_838F9DC8 (Rank #17): XDK LZX make_decode_table on host arrays with bulk Card() marks.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_83985098::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t nsyms = ctx.r4.u32;
  const uint32_t len_va = ctx.r5.u32;
  const uint32_t nbits = ctx.r6.u32 & 0xFFu;
  const uint32_t table_va = ctx.r7.u32;
  const uint32_t lr_va = ctx.r8.u32;
  if (nbits < 1u || nbits > 16u || nsyms < 1u || nsyms > 4096u) [[unlikely]] {
    return false;
  }
  const uint32_t table_size = 1u << nbits;
  if (!::banjo::hand::detail::Straight(len_va, nsyms) ||
      !::banjo::hand::detail::Straight(table_va, table_size * 2u) ||
      !::banjo::hand::detail::Straight(lr_va, nsyms * 8u)) [[unlikely]] {
    return false;
  }
  const uint8_t* len_p = Raw(base, len_va);
  uint8_t* table_p = Raw(base, table_va);

  uint32_t count[17] = {};
  for (uint32_t i = 0; i < nsyms; ++i) {
    const uint8_t len = len_p[i];
    if (len > 16u) [[unlikely]] {
      return false;
    }
    ++count[len];
  }
  uint32_t start[18];
  start[1] = 0u;
  for (uint32_t i = 1u; i <= 16u; ++i) {
    start[i + 1u] = start[i] + (count[i] << (16u - i));
  }
  if (start[17] != 65536u) {
    if (start[17] == 0u) {
      std::memset(table_p, 0, size_t(table_size) * 2u);
      Card(base, table_va, table_size * 2u);
      ctx.r3.u64 = 1u;
      return true;
    }
    ctx.r3.u64 = 0u;
    return true;
  }

  const uint32_t ju = 16u - nbits;
  uint32_t weight[17];
  for (uint32_t i = 1u; i <= nbits; ++i) {
    start[i] >>= ju;
    weight[i] = 1u << (nbits - i);
  }
  for (uint32_t i = nbits + 1u; i <= 16u; ++i) {
    weight[i] = 1u << (16u - i);
  }
  const uint32_t zero_from = start[nbits + 1u] >> ju;
  if (zero_from != 65536u && zero_from < table_size) {
    std::memset(table_p + size_t(zero_from) * 2u, 0, size_t(table_size - zero_from) * 2u);
  }

  uint32_t next_sym = nsyms;
  bool touched_lr = false;
  for (uint32_t sym = 0u; sym < nsyms; ++sym) {
    const uint8_t len = len_p[sym];
    if (len == 0u) continue;
    const uint32_t cur = start[len];
    const uint32_t next = cur + weight[len];
    start[len] = next;
    if (len <= nbits) {
      if (next > table_size) {
        Card(base, table_va, table_size * 2u);
        ctx.r3.u64 = 0u;
        return true;
      }
      const uint16_t be_sym = __builtin_bswap16(static_cast<uint16_t>(sym));
      for (uint32_t p = cur; p < next; ++p) {
        std::memcpy(table_p + size_t(p) * 2u, &be_sym, 2);
      }
    } else {
      uint32_t extra = len - nbits;
      uint32_t pos_va = table_va + ((cur >> ju) << 1);
      uint32_t bits = cur << nbits;
      do {
        uint16_t v = w38_detail::LoadBe16(base, pos_va);
        if (v == 0u) {
          if (next_sym >= 2u * nsyms || !::banjo::hand::detail::Straight(lr_va + next_sym * 4u, 4u)) [[unlikely]] {
            Card(base, table_va, table_size * 2u);
            if (touched_lr && next_sym > nsyms) {
              Card(base, lr_va + nsyms * 4u, (next_sym - nsyms) * 4u);
            }
            return false;
          }
          ::banjo::hand::wd_detail::Store32(base, lr_va + next_sym * 4u, 0u);
          v = static_cast<uint16_t>(static_cast<int16_t>(-static_cast<int32_t>(next_sym)));
          w38_detail::StoreBe16(base, pos_va, v);
          ++next_sym;
          touched_lr = true;
        }
        const uint32_t node_va = lr_va - (static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(v))) << 2);
        pos_va = (static_cast<int16_t>(bits) < 0) ? (node_va + 2u) : node_va;
        bits <<= 1;
      } while (--extra != 0u);
      w38_detail::StoreBe16(base, pos_va, static_cast<uint16_t>(sym));
      touched_lr = true;
    }
  }
  Card(base, table_va, table_size * 2u);
  if (touched_lr && next_sym > nsyms) {
    Card(base, lr_va + nsyms * 4u, (next_sym - nsyms) * 4u);
  }
  ctx.r3.u64 = 1u;
  return true;
}
#endif  // BANJO_HOT_SHARD_ID == 6

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 8
namespace n_8242AA90 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_8242AA90

// sub_8241AA60 (Rank #125): binary lower_bound over 16-byte entries keyed by u64 at +0.
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_8242AA90::Native>(PPCContext& ctx, uint8_t* base) {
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
#endif  // BANJO_HOT_SHARD_ID == 8

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 0
namespace n_8252AA88 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_8252AA88

struct Calls_8252AA88 {
  template <class S>
  [[gnu::always_inline]] static inline void sub_8254C320(PPCContext& ctx, uint8_t* base, S&) {
    ::sub_8254C320(ctx, base);
  }
};

template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_8252AA88::Native>(PPCContext& ctx, uint8_t* base) {
  ::banjo::hot::Fast s;
  return ::banjo::hand::n_8252AA88::Native<Calls_8252AA88>(ctx, base, s);
}
#endif  // BANJO_HOT_SHARD_ID == 0

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 2
namespace n_82423F18 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82423F18

template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82423F18::Native>(PPCContext& ctx, uint8_t* base) {
  ::banjo::hot::Fast s;
  return ::banjo::hand::n_82423F18::Native(ctx, base, s);
}
#endif  // BANJO_HOT_SHARD_ID == 2

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 11
namespace n_82431968 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_82431968

template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82431968::Native>(PPCContext& ctx, uint8_t* base) {
  ::banjo::hot::Fast s;
  return ::banjo::hand::n_82431968::Native(ctx, base, s);
}
#endif  // BANJO_HOT_SHARD_ID == 11

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 10
namespace n_839848D0 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_839848D0

template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_839848D0::Native>(PPCContext& ctx, uint8_t* base) {
  ::banjo::hot::Fast s;
  return ::banjo::hand::wd_lzx::RunTop<true>(ctx, base, s, &__imp__sub_83984128, &__imp__sub_839844A0);
}
#endif  // BANJO_HOT_SHARD_ID == 10

#if defined(BANJO_HOT_SHARD_ID) && BANJO_HOT_SHARD_ID == 6
namespace n_839840B8 {
BANJO_HOT_NATIVE_SPEC inline void Native(PPCContext& ctx, uint8_t* base);
}  // namespace n_839840B8

template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_839840B8::Native>(PPCContext& ctx, uint8_t* base) {
  ::banjo::hot::Fast s;
  return ::banjo::hand::wd_lzx::RunTop<false>(ctx, base, s, &__imp__sub_83983A78, &__imp__sub_83983D38);
}
#endif  // BANJO_HOT_SHARD_ID == 6

}  // namespace banjo::hot
