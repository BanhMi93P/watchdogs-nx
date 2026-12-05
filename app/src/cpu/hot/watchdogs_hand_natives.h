#pragma once
// Watch Dogs hand-written natives (exact bit-for-bit replacements for hottest guest functions).
// Included inside namespace banjo::hand after detail::* helpers in banjo_hand_natives.h.

namespace wd_detail {

[[gnu::always_inline]] inline uint32_t Load32(uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, ::banjo::hot::Raw(base, a), 4);
  return __builtin_bswap32(v);
}

[[gnu::always_inline]] inline uint64_t Load64(uint8_t* base, uint32_t a) {
  uint64_t v;
  std::memcpy(&v, ::banjo::hot::Raw(base, a), 8);
  return __builtin_bswap64(v);
}

[[gnu::always_inline]] inline void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(::banjo::hot::Raw(base, a), &v, 4);
}

[[gnu::always_inline]] inline void Store64(uint8_t* base, uint32_t a, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(::banjo::hot::Raw(base, a), &v, 8);
}

// Convert/normalize one big-endian 32-bit float exactly as PowerPC lfs + stfs does (flush denormals / quiet NaN),
// copying raw bytes on all finite normal/zero floats without float-double conversion overhead.
[[gnu::always_inline]] inline uint32_t CopyFloat32BitsAny(uint32_t raw_be) {
  const uint32_t u = __builtin_bswap32(raw_be);
  const uint32_t mag = u & 0x7FFFFFFFu;
  if (mag == 0u || uint32_t(mag - 0x00800000u) < 0x7F000000u) [[likely]]
    return raw_be;
  const float f = rex::ppc::DoubleToSingleAnyMode(rex::ppc::SingleToDoubleAnyMode(u));
  uint32_t out;
  std::memcpy(&out, &f, 4);
  return __builtin_bswap32(out);
}

}  // namespace wd_detail

// sub_838C7698 - XDK short/medium memcpy: r3 = dst, r4 = src, r5 = n.
// Unlike sub_838C7210 (memcpy_large), does NOT store r3 at -8(r1) and leaves r3 untouched.
namespace n_838C7698 {

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kMemcpy)) [[unlikely]] return false;
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32;
  s.Hand(kMemcpy, n);
  if (n == 0) return true;
  if (uint32_t(dst - src - 1u) < n - 1u) [[unlikely]] return false;  // forward overlap smears
  if (!detail::Straight(dst, n) || !detail::Straight(src, n)) [[unlikely]] return false;
  if (!s.Note(dst, n)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, n);
  uint8_t* d = ::banjo::hot::Raw(base, dst);
  const uint8_t* p = ::banjo::hot::Raw(base, src);
  if (n <= 64) {
    detail::CopySmall(d, p, n);
  } else if (n <= 128) {
    detail::CopyMedium(d, p, n);
  } else if (uint32_t(src - dst) < n) {
    std::memmove(d, p, n);
  } else {
    std::memcpy(d, p, n);
  }
  return true;
}

}  // namespace n_838C7698

// sub_838CB050 - XDK ASCII _stricmp: r3 = s1, r4 = s2; returns (int64_t)diff in r3.
// Note: checks c2 == 0 BEFORE lowercasing c1 ("A" vs "" returns 'A', not 'a').
namespace n_838CB050 {

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kWdStricmp)) [[unlikely]] return false;
  uint32_t a = ctx.r3.u32, b = ctx.r4.u32;
  s.Hand(kWdStricmp, 0);
  for (;;) {
    const uint32_t rem_a = 4096u - (a & 4095u);
    const uint32_t rem_b = 4096u - (b & 4095u);
    const uint32_t chunk = rem_a < rem_b ? rem_a : rem_b;
    const uint8_t* pa = ::banjo::hot::Raw(base, a);
    const uint8_t* pb = ::banjo::hot::Raw(base, b);
    for (uint32_t i = 0; i < chunk; ++i) {
      uint8_t c1 = pa[i];
      uint8_t c2 = pb[i];
      if (c2 == 0) {
        ctx.r3.s64 = int64_t(c1);
        return true;
      }
      if (c1 != c2) {
        if (c2 >= 65 && c2 <= 90) c2 |= 32;
        if (c1 >= 65 && c1 <= 90) c1 |= 32;
        if (c1 != c2) {
          ctx.r3.s64 = int64_t(c1) - int64_t(c2);
          return true;
        }
      }
    }
    if (uint64_t(a) + chunk > 0xFFFFFFFFull || uint64_t(b) + chunk > 0xFFFFFFFFull) [[unlikely]] return false;
    a += chunk;
    b += chunk;
  }
}

}  // namespace n_838CB050

// sub_83507AE0 - Lehmer hash bucket lookup:
// r3 = out_pair ({table, node} or {0, 0}), r4 = table, r5 = key_ptr.
namespace n_83507AE0 {

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  const uint32_t out = ctx.r3.u32, table = ctx.r4.u32, key_ptr = ctx.r5.u32;
  if (!detail::Straight(out, 8) || !detail::Straight(table, 16) || !detail::Straight(key_ptr, 4)) [[unlikely]]
    return false;
  s.Hand(kWdHashLookup, 1);
  const uint32_t buckets = wd_detail::Load32(base, table + 12u);
  uint32_t node = 0;
  if (buckets != 0) {
    const uint32_t num_buckets = wd_detail::Load32(base, table + 8u);
    if (num_buckets == 0) [[unlikely]] return false;
    const uint32_t key = wd_detail::Load32(base, key_ptr);
    const int32_t h = int32_t(key ^ 0xDEADBEEFu);
    const int32_t q = h / 127773;
    const int32_t rem = h - q * 127773;
    const int32_t v = int32_t(uint32_t(rem) * 16807u - uint32_t(q) * 2836u);
    const uint32_t hv = v < 0 ? (uint32_t(v) + 0x7FFFFFFFu) : uint32_t(v);
    const uint32_t bucket = hv % num_buckets;
    if (uint64_t(buckets) + uint64_t(bucket) * 4u + 4u > 0x100000000ull) [[unlikely]] return false;
    node = wd_detail::Load32(base, buckets + bucket * 4u);
    uint32_t steps = 0;
    while (node != 0) {
      if (++steps > 65536u || !detail::Straight(node, 8)) [[unlikely]] return false;
      if (wd_detail::Load32(base, node + 4u) == key) break;
      node = wd_detail::Load32(base, node);
    }
  }
  if (!s.Note(out, 8)) [[unlikely]] return true;
  ::banjo::hot::Card(base, out, 8);
  wd_detail::Store32(base, out, node ? table : 0u);
  wd_detail::Store32(base, out + 4u, node);
  return true;
}

}  // namespace n_83507AE0

// sub_82525948 - Buffer resize/alloc (via sub_82522F00) + fill n bytes:
// r3 = obj, r4 = fill_byte, r5 = n; calls sub_82522F00(obj, obj->size + obj->extra) then memsets dst[0..n).
namespace n_82525948 {

template <class C, class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kWdMemsetFill)) [[unlikely]] return false;
  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t obj = ctx.r3.u32, n = ctx.r5.u32;
  const uint8_t fill = ctx.r4.u8;
  const uint32_t frame = r1_orig - 112u;
  if (!detail::Straight(frame, 112) || !detail::Straight(obj, 8)) [[unlikely]] return false;
  s.Hand(kWdMemsetFill, n);

  const uint64_t saved_lr = ctx.lr;
  const uint64_t saved_r30 = ctx.r30.u64;
  const uint64_t saved_r31 = ctx.r31.u64;

  // Match original stack frame writes (needed for guard prefix check + stack chain parity).
  if (!s.Note(r1_orig - 24u, 20u)) [[unlikely]] return true;
  wd_detail::Store64(base, r1_orig - 24u, saved_r30);
  wd_detail::Store64(base, r1_orig - 16u, saved_r31);
  wd_detail::Store32(base, r1_orig - 8u, uint32_t(saved_lr));
  if (!s.Note(frame, 4u)) [[unlikely]] return true;
  wd_detail::Store32(base, frame, r1_orig);

  ctx.r1.u32 = frame;
  ctx.r4.u64 = uint64_t(wd_detail::Load32(base, obj + 4u) + wd_detail::Load32(base, obj));
  ctx.r30.u64 = fill;
  ctx.r31.u64 = n;
  ctx.lr = 0x82525974u;
  C::sub_82522F00(ctx, base, s);
  if (s.Stopped()) {
    ctx.r1.u32 = r1_orig;
    ctx.r30.u64 = saved_r30;
    ctx.r31.u64 = saved_r31;
    ctx.lr = saved_lr;
    return true;
  }

  const uint32_t dst = ctx.r3.u32;
  if (n != 0) {
    if (detail::Straight(dst, n)) {
      if (!s.Note(dst, n)) [[unlikely]] {
        ctx.r1.u32 = r1_orig;
        ctx.r30.u64 = saved_r30;
        ctx.r31.u64 = saved_r31;
        ctx.lr = saved_lr;
        return true;
      }
      ::banjo::hot::Card(base, dst, n);
      uint8_t* d = ::banjo::hot::Raw(base, dst);
      if (n <= 64u) {
        detail::FillSmall(d, fill, n);
      } else {
        std::memset(d, int(fill), n);
      }
    } else {
      for (uint32_t i = 0; i < n; ++i) {
        const uint32_t ea = dst + i;
        if (!s.Note(ea, 1u)) break;
        * ::banjo::hot::Raw(base, ea) = fill;
        ::banjo::hot::Card(base, ea, 1u);
      }
    }
  }
  ctx.r1.u32 = r1_orig;
  ctx.r30.u64 = saved_r30;
  ctx.r31.u64 = saved_r31;
  ctx.lr = saved_lr;
  return true;
}

}  // namespace n_82525948

// sub_824246A8 - Lock-free pool pop: r3 = pool (16-byte aligned), r4 = optional out_count_ptr.
// Avoids bouncing 16 bytes through guest stack -32(r1) with store cards and eliminates dummy stdcx/lwarx CAS writes.
namespace n_824246A8 {

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if constexpr (!std::is_same_v<S, ::banjo::hot::Fast>) {
    return false;  // let guarded logged runs use the exact copy without false atomic-prefix diffs
  }
#if BANJO_HOT_GUARD_FORMS
  if (::banjo::hot::InGuardAttempt()) [[unlikely]] {
    return false;
  }
#endif
  if (!On(kWdLockFreePool)) [[unlikely]] return false;
  const uint32_t pool = ctx.r3.u32, out_cnt = ctx.r4.u32;
  if ((pool & 7u) != 0 || !detail::Straight(pool, 16u)) [[unlikely]] return false;
  if (out_cnt && !detail::Straight(out_cnt, 4u)) [[unlikely]] return false;
  s.Hand(kWdLockFreePool, 0);

  auto* const head_ptr = reinterpret_cast<uint64_t*>(::banjo::hot::Raw(base, pool));
  uint64_t cur_be = __atomic_load_n(head_ptr, __ATOMIC_ACQUIRE);
  for (;;) {
    const uint64_t cur = __builtin_bswap64(cur_be);
    const uint32_t node_off = uint32_t(cur >> 32);
    if (node_off == 0u) {
      if (out_cnt) {
        wd_detail::Store32(base, out_cnt, 0u);
        ::banjo::hot::Card(base, out_cnt, 4u);
      }
      ctx.r3.u64 = 0u;
      return true;
    }
    const uint32_t arr_base = __builtin_bswap32(
        __atomic_load_n(reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, pool + 8u)), __ATOMIC_RELAXED));
    const uint32_t next_addr = arr_base + node_off;
    const uint32_t next_off = __builtin_bswap32(
        __atomic_load_n(reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, next_addr)), __ATOMIC_ACQUIRE));
    const uint32_t aba = (uint32_t(cur) + 0x00400000u) & 0xFFC00000u;
    const uint32_t new_cnt = (uint32_t(cur) - 1u) & 0x3FFFFFu;
    const uint64_t next_val = (uint64_t(next_off) << 32) | uint64_t(aba) | uint64_t(new_cnt);
    const uint64_t next_be = __builtin_bswap64(next_val);
    if (__atomic_compare_exchange_n(head_ptr, &cur_be, next_be, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      ::banjo::hot::Card(base, pool, 8u);
      if (out_cnt) {
        wd_detail::Store32(base, out_cnt, new_cnt);
        ::banjo::hot::Card(base, out_cnt, 4u);
      }
      ctx.r3.u64 = node_off;
      return true;
    }
  }
}

}  // namespace n_824246A8

// sub_8251FD50 - Lock-free pool push: r3 = pool, r4 = node_off, r5 = slot_off, r6 = inc_count.
// Uses atomic release store for next[slot_off] and a single 64-bit CAS without guest stack bounce.
namespace n_8251FD50 {

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if constexpr (!std::is_same_v<S, ::banjo::hot::Fast>) {
    return false;
  }
#if BANJO_HOT_GUARD_FORMS
  if (::banjo::hot::InGuardAttempt()) [[unlikely]] {
    return false;
  }
#endif
  if (!On(kWdLockFreePool)) [[unlikely]] return false;
  const uint32_t pool = ctx.r3.u32, node_off = ctx.r4.u32, slot_off = ctx.r5.u32;
  const uint32_t inc = ctx.r6.u32 & 0xFFFFu;
  if ((pool & 7u) != 0 || !detail::Straight(pool, 16u)) [[unlikely]] return false;
  s.Hand(kWdLockFreePool, 1);

  auto* const head_ptr = reinterpret_cast<uint64_t*>(::banjo::hot::Raw(base, pool));
  uint64_t cur_be = __atomic_load_n(head_ptr, __ATOMIC_ACQUIRE);
  for (;;) {
    const uint64_t cur = __builtin_bswap64(cur_be);
    const uint32_t old_off = uint32_t(cur >> 32);
    const uint32_t arr_base = __builtin_bswap32(
        __atomic_load_n(reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, pool + 8u)), __ATOMIC_RELAXED));
    const uint32_t link_addr = arr_base + slot_off;
    __atomic_store_n(reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, link_addr)), __builtin_bswap32(old_off),
                     __ATOMIC_RELEASE);
    ::banjo::hot::Card(base, link_addr, 4u);

    const uint32_t aba = (uint32_t(cur) + 0x00400000u) & 0xFFC00000u;
    const uint32_t new_cnt = (uint32_t(cur) + inc) & 0x3FFFFFu;
    const uint64_t next_val = (uint64_t(node_off) << 32) | uint64_t(aba) | uint64_t(new_cnt);
    const uint64_t next_be = __builtin_bswap64(next_val);
    if (__atomic_compare_exchange_n(head_ptr, &cur_be, next_be, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      ::banjo::hot::Card(base, pool, 8u);
      ctx.r3.u64 = new_cnt;
      return true;
    }
  }
}

}  // namespace n_8251FD50

namespace audio_deint {

// Shared helper for sub_8398BAB8 (interleave: planar->interleaved) and sub_8398BB80 (deinterleave: interleaved->planar).
template <bool kInterleave, class C, class S>
[[gnu::always_inline]] inline bool TransposeAudio(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  if (!On(kWdAudioDeint)) [[unlikely]] return false;
  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t out_ptr = ctx.r3.u32, obj = ctx.r4.u32, ch = ctx.r5.u32;
  const uint32_t frame = r1_orig - 128u;
  if (!detail::Straight(frame, 128u) || !detail::Straight(out_ptr, 4u) || !detail::Straight(obj, 32u))
    [[unlikely]] return false;
  s.Hand(kWdAudioDeint, 0);

  if (wd_detail::Load32(base, obj) == 0u) {
    if (!s.Note(r1_orig - 40u, 40u)) [[unlikely]] return true;
    wd_detail::Store64(base, r1_orig - 40u, ctx.r28.u64);
    wd_detail::Store64(base, r1_orig - 32u, ctx.r29.u64);
    wd_detail::Store64(base, r1_orig - 24u, ctx.r30.u64);
    wd_detail::Store64(base, r1_orig - 16u, ctx.r31.u64);
    wd_detail::Store32(base, r1_orig - 8u, uint32_t(ctx.lr));
    if (!s.Note(frame, 4u)) [[unlikely]] return true;
    wd_detail::Store32(base, frame, r1_orig);
    if (!s.Note(out_ptr, 4u)) [[unlikely]] return true;
    ::banjo::hot::Card(base, out_ptr, 4u);
    wd_detail::Store32(base, out_ptr, 0x80000001u);
    ctx.r3.u64 = out_ptr;
    return true;
  }
  if (ch == 0u) [[unlikely]] return false;  // preserve twllei r30,0 trap semantics

  const uint64_t saved_lr = ctx.lr;
  const uint64_t s28 = ctx.r28.u64, s29 = ctx.r29.u64, s30 = ctx.r30.u64, s31 = ctx.r31.u64;
  if (!s.Note(r1_orig - 40u, 40u)) [[unlikely]] return true;
  wd_detail::Store64(base, r1_orig - 40u, s28);
  wd_detail::Store64(base, r1_orig - 32u, s29);
  wd_detail::Store64(base, r1_orig - 24u, s30);
  wd_detail::Store64(base, r1_orig - 16u, s31);
  wd_detail::Store32(base, r1_orig - 8u, uint32_t(saved_lr));
  if (!s.Note(frame, 4u)) [[unlikely]] return true;
  wd_detail::Store32(base, frame, r1_orig);

  const uint32_t total_floats = wd_detail::Load32(base, obj + 8u);
  ctx.r1.u32 = frame;
  ctx.r3.u64 = frame + 80u;
  ctx.r4.u64 = obj;
  ctx.r5.u64 = total_floats;
  ctx.lr = kInterleave ? 0x8398BAFCu : 0x8398BBC4u;
  C::sub_839863F0(ctx, base, s);
  auto restore = [&] {
    ctx.r1.u32 = r1_orig;
    ctx.r28.u64 = s28;
    ctx.r29.u64 = s29;
    ctx.r30.u64 = s30;
    ctx.r31.u64 = s31;
    ctx.lr = saved_lr;
  };
  if (s.Stopped()) {
    restore();
    return true;
  }

  const uint32_t status = wd_detail::Load32(base, frame + 80u);
  if (status < 0x80000000u) {
    const uint32_t len_cur = wd_detail::Load32(base, obj + 8u);
    const uint32_t frames = len_cur / ch;
    const uint32_t buf_a = wd_detail::Load32(base, obj);
    const uint32_t buf_tmp = wd_detail::Load32(base, obj + 24u);
    const uint32_t bytes = len_cur * 4u;
    if (frames != 0u && bytes != 0u && detail::Straight(buf_a, bytes) && detail::Straight(buf_tmp, bytes)) {
      if (!s.Note(buf_tmp, bytes)) [[unlikely]] {
        restore();
        return true;
      }
      ::banjo::hot::Card(base, buf_tmp, bytes);
      const uint32_t* src_u32 = reinterpret_cast<const uint32_t*>(::banjo::hot::Raw(base, buf_a));
      uint32_t* tmp_u32 = reinterpret_cast<uint32_t*>(::banjo::hot::Raw(base, buf_tmp));
      if constexpr (kInterleave) {
        // sub_8398BAB8: planar src[c * frames + j] -> interleaved tmp[j * ch + c]
        uint32_t* dst_p = tmp_u32;
        for (uint32_t j = 0; j < frames; ++j) {
          for (uint32_t c = 0; c < ch; ++c) {
            *dst_p++ = wd_detail::CopyFloat32BitsAny(src_u32[c * frames + j]);
          }
        }
      } else {
        // sub_8398BB80: interleaved src[j * ch + c] -> planar tmp[c * frames + j]
        const uint32_t* src_p = src_u32;
        for (uint32_t j = 0; j < frames; ++j) {
          for (uint32_t c = 0; c < ch; ++c) {
            tmp_u32[c * frames + j] = wd_detail::CopyFloat32BitsAny(*src_p++);
          }
        }
      }
      if (!s.Note(buf_a, bytes)) [[unlikely]] {
        restore();
        return true;
      }
      ::banjo::hot::Card(base, buf_a, bytes);
      std::memcpy(::banjo::hot::Raw(base, buf_a), tmp_u32, bytes);
    } else if (bytes != 0u) {
      ctx.r3.u64 = buf_a;
      ctx.r4.u64 = buf_tmp;
      ctx.r5.u64 = bytes;
      ctx.lr = kInterleave ? 0x8398BB6Cu : 0x8398BC34u;
      C::sub_83A64520(ctx, base, s);
      if (s.Stopped()) {
        restore();
        return true;
      }
    }
  }

  if (!s.Note(out_ptr, 4u)) [[unlikely]] {
    restore();
    return true;
  }
  ::banjo::hot::Card(base, out_ptr, 4u);
  wd_detail::Store32(base, out_ptr, status);
  ctx.r3.u64 = out_ptr;
  restore();
  return true;
}

}  // namespace audio_deint

namespace n_8398BAB8 {
template <class C, class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return audio_deint::TransposeAudio<true, C, S>(ctx, base, s);
}
}  // namespace n_8398BAB8

namespace n_8398BB80 {
template <class C, class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return audio_deint::TransposeAudio<false, C, S>(ctx, base, s);
}
}  // namespace n_8398BB80
