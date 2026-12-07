// Wave 38 strong hand-written replacements for hot non-bulk Watch Dogs functions.
// These override the weak DEFINE_REX_FUNC aliases emitted by recompiler outputs without editing generated/hot headers.
#include "renut_pch.h"

#include "cpu/banjo_hot_guest.h"
#include "cpu/hot/banjo_hand_natives.h"

#include <cstring>

REX_EXTERN(__imp__sub_832F18B0);
REX_EXTERN(__imp__sub_832F16D0);
REX_EXTERN(__imp__sub_838CC9D8);
REX_EXTERN(__imp__sub_838CA8F0);
REX_EXTERN(__imp__sub_838C9070);

namespace watchdogs::wave38 {

template <uint32_t kShift>
[[gnu::always_inline]] inline void JobRingPop(PPCContext& __restrict ctx, uint8_t* base, ::PPCFunc* fallback) {
  constexpr uint32_t kSlots = 1u << kShift;
  constexpr uint32_t kMask = kSlots - 1u;
  const uint32_t q = ctx.r3.u32;
  if ((q & 7u) != 0u || !::banjo::hand::detail::Straight(q, 8u + kSlots * 8u)) [[unlikely]] {
    fallback(ctx, base);
    return;
  }
  auto* const head_p = reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, q));
  auto* const tail_p = reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, q + 4u));
  for (;;) {
    const uint32_t head = __builtin_bswap32(__atomic_load_n(head_p, __ATOMIC_ACQUIRE));
    const uint32_t tail = __builtin_bswap32(__atomic_load_n(tail_p, __ATOMIC_ACQUIRE));
    if (head == tail) {
      ctx.r3.u64 = 0u;
      return;
    }
    const uint32_t expected_gen = (head >> kShift) & 0xFFFFu;
    const uint32_t slot = head & kMask;
    const uint32_t slot_va = q + ((slot + 1u) << 3);
    auto* const slot_p = reinterpret_cast<uint64_t*>(::banjo::hot::Raw(base, slot_va));
    const uint64_t e_be = __atomic_load_n(slot_p, __ATOMIC_ACQUIRE);
    const uint64_t e = __builtin_bswap64(e_be);
    const uint32_t ptr = uint32_t(e >> 32);
    if (ptr == 0u) {
      uint32_t exp_h = __builtin_bswap32(head);
      if (__atomic_compare_exchange_n(head_p, &exp_h, __builtin_bswap32(head + 1u), false, __ATOMIC_ACQ_REL,
                                      __ATOMIC_RELAXED)) {
        ::banjo::hot::Card(base, q, 4u);
      }
      continue;
    }
    if ((uint32_t(e) & 0xFFFFu) != expected_gen) {
      continue;
    }
    const uint32_t cnt = uint32_t((e >> 17) & 0x7FFFu);
    const uint64_t new_e =
        (cnt == 1u) ? uint64_t((expected_gen + 1u) & 0xFFFFu)
                    : ((uint64_t(uint32_t(ptr + 4u)) << 32) | (uint64_t((cnt - 1u) & 0x7FFFu) << 17) |
                       (e & 0x10000ull) | uint64_t(expected_gen));
    uint64_t exp_e_be = e_be;
    if (!__atomic_compare_exchange_n(slot_p, &exp_e_be, __builtin_bswap64(new_e), false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_RELAXED)) {
      continue;
    }
    ::banjo::hot::Card(base, slot_va, 8u);
    if ((new_e >> 32) == 0u) {
      uint32_t exp_h = __builtin_bswap32(head);
      if (__atomic_compare_exchange_n(head_p, &exp_h, __builtin_bswap32(head + 1u), false, __ATOMIC_ACQ_REL,
                                      __ATOMIC_RELAXED)) {
        ::banjo::hot::Card(base, q, 4u);
      }
    }
    if ((ptr & 3u) == 0u && ::banjo::hand::detail::Straight(ptr, 4u)) [[likely]] {
      auto* const task_p = reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, ptr));
      if ((e & 0x10000ull) != 0ull) {
        const uint32_t val = __builtin_bswap32(__atomic_exchange_n(task_p, 0u, __ATOMIC_ACQ_REL));
        ::banjo::hot::Card(base, ptr, 4u);
        ctx.r3.u64 = val;
      } else {
        ctx.r3.u64 = __builtin_bswap32(__atomic_load_n(task_p, __ATOMIC_SEQ_CST));
      }
    } else if (::banjo::hand::detail::Straight(ptr, 4u)) {
      if ((e & 0x10000ull) != 0ull) {
        const uint32_t val = ::banjo::hand::wd_detail::Load32(base, ptr);
        ::banjo::hand::wd_detail::Store32(base, ptr, 0u);
        ::banjo::hot::Card(base, ptr, 4u);
        ctx.r3.u64 = val;
      } else {
        ctx.r3.u64 = ::banjo::hand::wd_detail::Load32(base, ptr);
      }
    } else {
      ctx.r3.u64 = 0u;
    }
    return;
  }
}

}  // namespace watchdogs::wave38

// Disrupt 2048-slot work-stealing job queue pop (Rank #50).
BANJO_HOT_SYM_DECL(sub_832F18B0)
REX_HOOK_RAW(sub_832F18B0) { ::watchdogs::wave38::JobRingPop<11u>(ctx, base, &__imp__sub_832F18B0); }

// Disrupt 128-slot work-stealing job queue pop (twin of sub_832F18B0).
BANJO_HOT_SYM_DECL(sub_832F16D0)
REX_HOOK_RAW(sub_832F16D0) { ::watchdogs::wave38::JobRingPop<7u>(ctx, base, &__imp__sub_832F16D0); }

// __uint64_to_double helper (100 callers).
BANJO_HOT_SYM_DECL(sub_838C7740)
REX_HOOK_RAW(sub_838C7740) {
  (void)base;
  const uint64_t x = ctx.r3.u64;
  if (x == 0ull) {
    ctx.f1.u64 = 0ull;
  } else if (x < (1ull << 53)) [[likely]] {
    ctx.f1.f64 = static_cast<double>(x);
  } else {
    const int c = __builtin_clzll(x);
    ctx.f1.u64 = (uint64_t(1086 - c) << 52) | (((x << c) >> 11) & 0xFFFFFFFFFFFFFull);
  }
}

// CRT wcscmp on big-endian UTF-16 strings.
BANJO_HOT_SYM_DECL(sub_838CC9D8)
REX_HOOK_RAW(sub_838CC9D8) {
  uint32_t a = ctx.r3.u32;
  uint32_t b = ctx.r4.u32;
  for (;;) {
    const uint32_t rem_a = (4096u - (a & 4095u)) & ~1u;
    const uint32_t rem_b = (4096u - (b & 4095u)) & ~1u;
    const uint32_t chunk = (rem_a < rem_b ? rem_a : rem_b);
    if (chunk == 0u || !::banjo::hand::detail::Straight(a, chunk) || !::banjo::hand::detail::Straight(b, chunk))
        [[unlikely]] {
      __imp__sub_838CC9D8(ctx, base);
      return;
    }
    const uint8_t* pa = ::banjo::hot::Raw(base, a);
    const uint8_t* pb = ::banjo::hot::Raw(base, b);
    const uint32_t units = chunk >> 1;
    for (uint32_t i = 0; i < units; ++i) {
      uint16_t b1 = 0, b2 = 0;
      std::memcpy(&b1, pa + size_t(i) * 2u, 2);
      std::memcpy(&b2, pb + size_t(i) * 2u, 2);
      const uint16_t c1 = __builtin_bswap16(b1);
      const uint16_t c2 = __builtin_bswap16(b2);
      if (c1 != c2) {
        ctx.r3.s64 = (c1 < c2) ? -1 : 1;
        return;
      }
      if (c1 == 0u) {
        ctx.r3.s64 = 0;
        return;
      }
    }
    if (uint64_t(a) + chunk > 0xFFFFFFFFull || uint64_t(b) + chunk > 0xFFFFFFFFull) [[unlikely]] {
      __imp__sub_838CC9D8(ctx, base);
      return;
    }
    a += chunk;
    b += chunk;
  }
}

// CRT strchr.
BANJO_HOT_SYM_DECL(sub_838CA8F0)
REX_HOOK_RAW(sub_838CA8F0) {
  uint32_t s = ctx.r3.u32;
  const uint32_t ch = ctx.r4.u32;
  if (ch > 255u) {
    // Verify string contains NUL or match semantics: wait - PPC checks c == 0 BEFORE c == ch, so c (0..255) != ch (>255)
    // means PPC scans until c == 0 and returns 0! Return 0 directly once Straight holds or let original scan.
    // Scan cleanly without assuming infinite memory; usually short C strings.
  }
  for (;;) {
    const uint32_t chunk = 4096u - (s & 4095u);
    if (!::banjo::hand::detail::Straight(s, chunk)) [[unlikely]] {
      ctx.r3.u64 = s;
      __imp__sub_838CA8F0(ctx, base);
      return;
    }
    const uint8_t* p = ::banjo::hot::Raw(base, s);
    if (ch == 0u) {
      if (const void* hit = std::memchr(p, 0, chunk)) {
        ctx.r3.u64 = s + static_cast<uint32_t>(static_cast<const uint8_t*>(hit) - p);
        return;
      }
    } else if (ch > 255u) {
      if (std::memchr(p, 0, chunk) != nullptr) {
        ctx.r3.u64 = 0u;
        return;
      }
    } else {
      const uint8_t needle = static_cast<uint8_t>(ch);
      for (uint32_t i = 0; i < chunk; ++i) {
        const uint8_t c = p[i];
        if (c == 0u) {
          ctx.r3.u64 = 0u;
          return;
        }
        if (c == needle) {
          ctx.r3.u64 = s + i;
          return;
        }
      }
    }
    if (uint64_t(s) + chunk > 0xFFFFFFFFull) [[unlikely]] {
      ctx.r3.u64 = s;
      __imp__sub_838CA8F0(ctx, base);
      return;
    }
    s += chunk;
  }
}

// CRT strncmp.
BANJO_HOT_SYM_DECL(sub_838C9070)
REX_HOOK_RAW(sub_838C9070) {
  const int32_t n_signed = ctx.r5.s32;
  if (n_signed <= 0) {
    ctx.r3.s64 = 0;
    return;
  }
  uint32_t rem = static_cast<uint32_t>(n_signed);
  uint32_t a = ctx.r3.u32;
  uint32_t b = ctx.r4.u32;
  while (rem > 0u) {
    const uint32_t rem_a = 4096u - (a & 4095u);
    const uint32_t rem_b = 4096u - (b & 4095u);
    uint32_t chunk = rem_a < rem_b ? rem_a : rem_b;
    if (rem < chunk) chunk = rem;
    if (!::banjo::hand::detail::Straight(a, chunk) || !::banjo::hand::detail::Straight(b, chunk)) [[unlikely]] {
      ctx.r3.u64 = a;
      ctx.r4.u64 = b;
      ctx.r5.u64 = rem;
      __imp__sub_838C9070(ctx, base);
      return;
    }
    const uint8_t* pa = ::banjo::hot::Raw(base, a);
    const uint8_t* pb = ::banjo::hot::Raw(base, b);
    for (uint32_t i = 0; i < chunk; ++i) {
      const uint8_t c1 = pa[i];
      const uint8_t c2 = pb[i];
      if (c1 != c2 || c1 == 0u) {
        ctx.r3.s64 = static_cast<int64_t>(uint32_t(c1)) - static_cast<int64_t>(uint32_t(c2));
        return;
      }
    }
    rem -= chunk;
    if (rem == 0u) break;
    if (uint64_t(a) + chunk > 0xFFFFFFFFull || uint64_t(b) + chunk > 0xFFFFFFFFull) [[unlikely]] {
      ctx.r3.u64 = a;
      ctx.r4.u64 = b;
      ctx.r5.u64 = rem + chunk;
      __imp__sub_838C9070(ctx, base);
      return;
    }
    a += chunk;
    b += chunk;
  }
  ctx.r3.s64 = 0;
}
