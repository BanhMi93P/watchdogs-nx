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

#if defined(__aarch64__)
[[gnu::always_inline]] inline uint32x4_t CopyFloat32BitsAny4(uint32x4_t raw_be) {
  const uint32x4_t u = vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(raw_be)));
  const uint32x4_t mag = vandq_u32(u, vdupq_n_u32(0x7FFFFFFFu));
  const uint32x4_t is_zero = vceqq_u32(mag, vdupq_n_u32(0u));
  const uint32x4_t is_norm = vcltq_u32(vsubq_u32(mag, vdupq_n_u32(0x00800000u)), vdupq_n_u32(0x7F000000u));
  if (vminvq_u32(vorrq_u32(is_zero, is_norm)) != 0u) [[likely]]
    return raw_be;
  alignas(16) uint32_t lanes[4];
  vst1q_u32(lanes, raw_be);
  for (int i = 0; i < 4; ++i)
    lanes[i] = CopyFloat32BitsAny(lanes[i]);
  return vld1q_u32(lanes);
}
#endif

[[gnu::always_inline]] inline float LoadF32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

[[gnu::always_inline]] inline void StoreF32(uint8_t* p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}

[[gnu::always_inline]] inline bool Overlap(uint32_t a, uint32_t n, uint32_t b, uint32_t m) {
  return uint64_t(a) < uint64_t(b) + m && uint64_t(b) < uint64_t(a) + n;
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
        uint32_t j = 0;
#if defined(__aarch64__)
        if (ch == 2u) {
          const uint32_t* p0 = src_u32;
          const uint32_t* p1 = src_u32 + frames;
          for (; j + 4u <= frames; j += 4u) {
            uint32x4x2_t v;
            v.val[0] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p0 + j));
            v.val[1] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p1 + j));
            vst2q_u32(tmp_u32 + j * 2u, v);
          }
        } else if (ch == 4u) {
          const uint32_t* p0 = src_u32;
          const uint32_t* p1 = src_u32 + frames;
          const uint32_t* p2 = src_u32 + frames * 2u;
          const uint32_t* p3 = src_u32 + frames * 3u;
          for (; j + 4u <= frames; j += 4u) {
            uint32x4x4_t v;
            v.val[0] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p0 + j));
            v.val[1] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p1 + j));
            v.val[2] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p2 + j));
            v.val[3] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p3 + j));
            vst4q_u32(tmp_u32 + j * 4u, v);
          }
        } else if (ch == 3u) {
          const uint32_t* p0 = src_u32;
          const uint32_t* p1 = src_u32 + frames;
          const uint32_t* p2 = src_u32 + frames * 2u;
          for (; j + 4u <= frames; j += 4u) {
            uint32x4x3_t v;
            v.val[0] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p0 + j));
            v.val[1] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p1 + j));
            v.val[2] = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p2 + j));
            vst3q_u32(tmp_u32 + j * 3u, v);
          }
        } else if (ch == 6u) {
          const uint32_t* p0 = src_u32;
          const uint32_t* p1 = src_u32 + frames;
          const uint32_t* p2 = src_u32 + frames * 2u;
          const uint32_t* p3 = src_u32 + frames * 3u;
          const uint32_t* p4 = src_u32 + frames * 4u;
          const uint32_t* p5 = src_u32 + frames * 5u;
          for (; j + 4u <= frames; j += 4u) {
            const uint32x4_t v0 = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p0 + j));
            const uint32x4_t v1 = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p1 + j));
            const uint32x4_t v2 = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p2 + j));
            const uint32x4_t v3 = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p3 + j));
            const uint32x4_t v4 = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p4 + j));
            const uint32x4_t v5 = wd_detail::CopyFloat32BitsAny4(vld1q_u32(p5 + j));
            const uint32x4_t t01_lo = vzip1q_u32(v0, v1);
            const uint32x4_t t01_hi = vzip2q_u32(v0, v1);
            const uint32x4_t t23_lo = vzip1q_u32(v2, v3);
            const uint32x4_t t23_hi = vzip2q_u32(v2, v3);
            const uint32x4_t t45_lo = vzip1q_u32(v4, v5);
            const uint32x4_t t45_hi = vzip2q_u32(v4, v5);
            uint32_t* dst6 = tmp_u32 + j * 6u;
            vst1q_u32(dst6 + 0u, vcombine_u32(vget_low_u32(t01_lo), vget_low_u32(t23_lo)));
            vst1q_u32(dst6 + 4u, vcombine_u32(vget_low_u32(t45_lo), vget_high_u32(t01_lo)));
            vst1q_u32(dst6 + 8u, vcombine_u32(vget_high_u32(t23_lo), vget_high_u32(t45_lo)));
            vst1q_u32(dst6 + 12u, vcombine_u32(vget_low_u32(t01_hi), vget_low_u32(t23_hi)));
            vst1q_u32(dst6 + 16u, vcombine_u32(vget_low_u32(t45_hi), vget_high_u32(t01_hi)));
            vst1q_u32(dst6 + 20u, vcombine_u32(vget_high_u32(t23_hi), vget_high_u32(t45_hi)));
          }
        } else if (ch == 1u) {
          for (; j + 4u <= frames; j += 4u)
            vst1q_u32(tmp_u32 + j, wd_detail::CopyFloat32BitsAny4(vld1q_u32(src_u32 + j)));
        }
#endif
        uint32_t* dst_p = tmp_u32 + j * ch;
        for (; j < frames; ++j) {
          for (uint32_t c = 0; c < ch; ++c) {
            *dst_p++ = wd_detail::CopyFloat32BitsAny(src_u32[c * frames + j]);
          }
        }
      } else {
        // sub_8398BB80: interleaved src[j * ch + c] -> planar tmp[c * frames + j]
        uint32_t j = 0;
#if defined(__aarch64__)
        if (ch == 2u) {
          uint32_t* d0 = tmp_u32;
          uint32_t* d1 = tmp_u32 + frames;
          for (; j + 4u <= frames; j += 4u) {
            const uint32x4x2_t v = vld2q_u32(src_u32 + j * 2u);
            vst1q_u32(d0 + j, wd_detail::CopyFloat32BitsAny4(v.val[0]));
            vst1q_u32(d1 + j, wd_detail::CopyFloat32BitsAny4(v.val[1]));
          }
        } else if (ch == 4u) {
          uint32_t* d0 = tmp_u32;
          uint32_t* d1 = tmp_u32 + frames;
          uint32_t* d2 = tmp_u32 + frames * 2u;
          uint32_t* d3 = tmp_u32 + frames * 3u;
          for (; j + 4u <= frames; j += 4u) {
            const uint32x4x4_t v = vld4q_u32(src_u32 + j * 4u);
            vst1q_u32(d0 + j, wd_detail::CopyFloat32BitsAny4(v.val[0]));
            vst1q_u32(d1 + j, wd_detail::CopyFloat32BitsAny4(v.val[1]));
            vst1q_u32(d2 + j, wd_detail::CopyFloat32BitsAny4(v.val[2]));
            vst1q_u32(d3 + j, wd_detail::CopyFloat32BitsAny4(v.val[3]));
          }
        } else if (ch == 3u) {
          uint32_t* d0 = tmp_u32;
          uint32_t* d1 = tmp_u32 + frames;
          uint32_t* d2 = tmp_u32 + frames * 2u;
          for (; j + 4u <= frames; j += 4u) {
            const uint32x4x3_t v = vld3q_u32(src_u32 + j * 3u);
            vst1q_u32(d0 + j, wd_detail::CopyFloat32BitsAny4(v.val[0]));
            vst1q_u32(d1 + j, wd_detail::CopyFloat32BitsAny4(v.val[1]));
            vst1q_u32(d2 + j, wd_detail::CopyFloat32BitsAny4(v.val[2]));
          }
        } else if (ch == 6u) {
          uint32_t* d0 = tmp_u32;
          uint32_t* d1 = tmp_u32 + frames;
          uint32_t* d2 = tmp_u32 + frames * 2u;
          uint32_t* d3 = tmp_u32 + frames * 3u;
          uint32_t* d4 = tmp_u32 + frames * 4u;
          uint32_t* d5 = tmp_u32 + frames * 5u;
          for (; j + 4u <= frames; j += 4u) {
            const uint32_t* src6 = src_u32 + j * 6u;
            const uint32x4_t q0 = vld1q_u32(src6 + 0u);
            const uint32x4_t q1 = vld1q_u32(src6 + 4u);
            const uint32x4_t q2 = vld1q_u32(src6 + 8u);
            const uint32x4_t q3 = vld1q_u32(src6 + 12u);
            const uint32x4_t q4 = vld1q_u32(src6 + 16u);
            const uint32x4_t q5 = vld1q_u32(src6 + 20u);
            const uint32x4_t t01_lo = vcombine_u32(vget_low_u32(q0), vget_high_u32(q1));
            const uint32x4_t t23_lo = vcombine_u32(vget_high_u32(q0), vget_low_u32(q2));
            const uint32x4_t t45_lo = vcombine_u32(vget_low_u32(q1), vget_high_u32(q2));
            const uint32x4_t t01_hi = vcombine_u32(vget_low_u32(q3), vget_high_u32(q4));
            const uint32x4_t t23_hi = vcombine_u32(vget_high_u32(q3), vget_low_u32(q5));
            const uint32x4_t t45_hi = vcombine_u32(vget_low_u32(q4), vget_high_u32(q5));
            vst1q_u32(d0 + j, wd_detail::CopyFloat32BitsAny4(vuzp1q_u32(t01_lo, t01_hi)));
            vst1q_u32(d1 + j, wd_detail::CopyFloat32BitsAny4(vuzp2q_u32(t01_lo, t01_hi)));
            vst1q_u32(d2 + j, wd_detail::CopyFloat32BitsAny4(vuzp1q_u32(t23_lo, t23_hi)));
            vst1q_u32(d3 + j, wd_detail::CopyFloat32BitsAny4(vuzp2q_u32(t23_lo, t23_hi)));
            vst1q_u32(d4 + j, wd_detail::CopyFloat32BitsAny4(vuzp1q_u32(t45_lo, t45_hi)));
            vst1q_u32(d5 + j, wd_detail::CopyFloat32BitsAny4(vuzp2q_u32(t45_lo, t45_hi)));
          }
        } else if (ch == 1u) {
          for (; j + 4u <= frames; j += 4u)
            vst1q_u32(tmp_u32 + j, wd_detail::CopyFloat32BitsAny4(vld1q_u32(src_u32 + j)));
        }
#endif
        const uint32_t* src_p = src_u32 + j * ch;
        for (; j < frames; ++j) {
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

// sub_8241A750 - XDK vectorized XMemSet: r3 = dst, r4 = fill_byte, r5 = n.
// Saves r29-r31 & lr at [r1-32, r1-4), leaves r3/r29/r30/r31 untouched, fills [dst, dst+n) with r4.u8.
namespace n_8241A750 {

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kMemset)) [[unlikely]] return false;
  if (ctx.r5.u64 >> 32) [[unlikely]] return false;
  const uint32_t dst = ctx.r3.u32, n = ctx.r5.u32;
  const uint32_t slot = ctx.r1.u32 - 32u;
  if (!detail::Straight(slot, 28u)) [[unlikely]] return false;
  if (n != 0u) {
    if (!detail::Straight(dst, n) || wd_detail::Overlap(dst, n, slot, 28u)) [[unlikely]] return false;
  }
  s.Hand(kMemset, n);
  if (!s.Note(slot, 28u)) [[unlikely]] return true;
  wd_detail::Store64(base, slot, ctx.r29.u64);
  wd_detail::Store64(base, slot + 8u, ctx.r30.u64);
  wd_detail::Store64(base, slot + 16u, ctx.r31.u64);
  wd_detail::Store32(base, slot + 24u, uint32_t(ctx.lr));
  if (n == 0u) return true;
  if (!s.Note(dst, n)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, n);
  uint8_t* d = ::banjo::hot::Raw(base, dst);
  if (n <= 64u) {
    detail::FillSmall(d, ctx.r4.u8, n);
  } else {
    std::memset(d, int(ctx.r4.u8), n);
  }
  return true;
}

}  // namespace n_8241A750

// sub_839414D8 (float32 -> float32) and sub_839437E0 (int16 PCM -> float32):
// Dare/XAudio2 ramped 1/2/4-channel gain mixers (pure leaf VMX loops).
namespace wd_audio_mix {

template <bool kPcm16, class S>
[[gnu::always_inline]] inline bool Run(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kWdAudioMix)) [[unlikely]] return false;
  const uint32_t params = ctx.r3.u32;
  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t stack_lo = r1_orig - 64u;
  if (!detail::Straight(params, 40u) || !detail::Straight(stack_lo, 64u)) [[unlikely]] return false;

  uint32_t src = wd_detail::Load32(base, params + 0u);
  uint32_t dst = wd_detail::Load32(base, params + 4u);
  const uint32_t gain_ptr = wd_detail::Load32(base, params + 8u);
  const uint32_t step_ptr = wd_detail::Load32(base, params + 12u);
  uint32_t count = wd_detail::Load32(base, params + 20u);
  const uint32_t mode = wd_detail::Load32(base, params + 24u);
  const int32_t accum = int32_t(wd_detail::Load32(base, params + 32u));
  const int32_t mono_flag = int32_t(wd_detail::Load32(base, params + 36u));

  const bool is_mode1 = (mono_flag != 0) || (mode == 1u);
  if (!is_mode1 && mode != 2u && mode != 4u) [[unlikely]] return false;
  if ((dst & 3u) != 0u) [[unlikely]] return false;
  if constexpr (kPcm16) {
    if ((src & 1u) != 0u) [[unlikely]] return false;
  }

  const uint32_t gain_span = is_mode1 ? 4u : (mode == 2u ? 16u : 64u);
  if (!detail::Straight(gain_ptr, gain_span)) [[unlikely]] return false;
  if (step_ptr != 0u && !detail::Straight(step_ptr, gain_span)) [[unlikely]] return false;
  if (count > 0x0FFFFFFFu) [[unlikely]] return false;
  const uint32_t src_bytes = count * (kPcm16 ? 2u : 4u);
  const uint32_t dst_bytes = count * 4u;
  if (count != 0u) {
    if (!detail::Straight(src, src_bytes) || !detail::Straight(dst, dst_bytes)) [[unlikely]] return false;
    if (wd_detail::Overlap(dst, dst_bytes, stack_lo, 64u)) [[unlikely]] return false;
    if constexpr (kPcm16) {
      if (wd_detail::Overlap(dst, dst_bytes, src, src_bytes)) [[unlikely]] return false;
    } else {
      if (dst != src && wd_detail::Overlap(dst, dst_bytes, src, src_bytes)) [[unlikely]] return false;
    }
  }

  s.Hand(kWdAudioMix, count);

  // Build initial 4-lane gain (g) and per-4-sample step (st) vectors identically to PPC prologue.
  float gv[4], sv[4];
  const uint8_t* gp = ::banjo::hot::Raw(base, gain_ptr);
  const uint8_t* sp = step_ptr ? ::banjo::hot::Raw(base, step_ptr) : nullptr;
  if (is_mode1) {
    const uint32_t g0_raw = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr));
    float g0;
    std::memcpy(&g0, &g0_raw, 4);
    if (!sp) {
      gv[0] = gv[1] = gv[2] = gv[3] = g0;
      sv[0] = sv[1] = sv[2] = sv[3] = 0.0f;
    } else {
      ctx.fpscr.disableFlushMode();
      const double ds = double(wd_detail::LoadF32(sp));
      const double dg = double(wd_detail::LoadF32(gp));
      const float g1 = float(dg + ds);
      const float g2 = float(REX_FMADDS(ds, 2.0, dg));
      const float g3 = float(REX_FMADDS(ds, 3.0, dg));
      const float s4 = float(ds * 4.0);
      gv[0] = g0;
      gv[1] = g1;
      gv[2] = g2;
      gv[3] = g3;
      sv[0] = sv[1] = sv[2] = sv[3] = s4;
    }
  } else if (mode == 2u) {
    const uint32_t g0_raw = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr));
    const uint32_t g1_raw = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr + 12u));
    float g0, g1;
    std::memcpy(&g0, &g0_raw, 4);
    std::memcpy(&g1, &g1_raw, 4);
    if (!sp) {
      gv[0] = gv[2] = g0;
      gv[1] = gv[3] = g1;
      sv[0] = sv[1] = sv[2] = sv[3] = 0.0f;
    } else {
      ctx.fpscr.disableFlushMode();
      const double ds0 = double(wd_detail::LoadF32(sp));
      const double ds1 = double(wd_detail::LoadF32(sp + 12));
      const double dg0 = double(wd_detail::LoadF32(gp));
      const double dg1 = double(wd_detail::LoadF32(gp + 12));
      const float s2_0 = float(ds0 * 2.0);
      const float s2_1 = float(ds1 * 2.0);
      gv[0] = g0;
      gv[1] = g1;
      gv[2] = float(ds0 + dg0);
      gv[3] = float(ds1 + dg1);
      sv[0] = sv[2] = s2_0;
      sv[1] = sv[3] = s2_1;
    }
  } else {
    for (uint32_t i = 0; i < 4u; ++i) {
      const uint32_t gr = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr + i * 20u));
      std::memcpy(&gv[i], &gr, 4);
      if (sp) {
        const uint32_t sr = rex::ppc::QuietSingleBits(wd_detail::Load32(base, step_ptr + i * 20u));
        std::memcpy(&sv[i], &sr, 4);
      } else {
        sv[i] = 0.0f;
      }
    }
  }

  // Match red-zone stack stores so guarded runs stay byte-identical.
  if (!s.Note(stack_lo, 64u)) [[unlikely]] return true;
  uint8_t* st_raw = ::banjo::hot::Raw(base, stack_lo);
  for (uint32_t i = 0; i < 4u; ++i) {
    wd_detail::StoreF32(st_raw + i * 4u, gv[i]);
    wd_detail::StoreF32(st_raw + 16u + i * 4u, sv[i]);
  }
  wd_detail::StoreF32(st_raw + 32u, 1.0f);
  std::memset(st_raw + 36u, 0, 12u);
  wd_detail::Store64(base, r1_orig - 16u, ctx.r30.u64);
  wd_detail::Store64(base, r1_orig - 8u, ctx.r31.u64);

  if (count == 0u) return true;
  if (!s.Note(dst, dst_bytes)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, dst_bytes);

  const uint8_t* sp_cur = ::banjo::hot::Raw(base, src);
  uint8_t* dp_cur = ::banjo::hot::Raw(base, dst);

  auto step_scalar = [&]() {
    float sample;
    if constexpr (kPcm16) {
      uint16_t raw;
      std::memcpy(&raw, sp_cur, 2);
      const int16_t s16 = int16_t(__builtin_bswap16(raw));
      sample = float(int32_t(s16)) * (1.0f / 32768.0f);
      sp_cur += 2;
    } else {
      sample = wd_detail::LoadF32(sp_cur);
      sp_cur += 4;
    }
    float res = sample * gv[0];
    if (accum != 0)
      res = res + wd_detail::LoadF32(dp_cur);
    wd_detail::StoreF32(dp_cur, res);
    dp_cur += 4;
    const float next_g = gv[0] + sv[0];
    gv[0] = gv[1];
    gv[1] = gv[2];
    gv[2] = gv[3];
    gv[3] = next_g;
    const float s0 = sv[0];
    sv[0] = sv[1];
    sv[1] = sv[2];
    sv[2] = sv[3];
    sv[3] = s0;
  };

  ctx.fpscr.enableFlushMode();
  if ((dst & 0x3Cu) != 0u && count > 15u) {
    uint32_t d_align = dst;
    while ((d_align & 0x3Cu) != 0u) {
      step_scalar();
      d_align += 4u;
      --count;
    }
  }

  const uint32_t blocks = count >> 4;
  if (blocks != 0u) {
    count &= 15u;
#if defined(__aarch64__)
    auto load_f32x4 = [](const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); };
    auto store_f32x4 = [](uint8_t* p, float32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); };
#if defined(REX_VMX_FUSED_MADD)
    auto madd = [](float32x4_t a, float32x4_t g, float32x4_t b) { return vfmaq_f32(b, a, g); };
#else
    auto madd = [](float32x4_t a, float32x4_t g, float32x4_t b) { return vaddq_f32(vmulq_f32(a, g), b); };
#endif
    float32x4_t vg = vld1q_f32(gv);
    const float32x4_t vs = vld1q_f32(sv);
    if (accum != 0) {
      for (uint32_t b = 0; b < blocks; ++b) {
        float32x4_t a0, a1, a2, a3;
        if constexpr (kPcm16) {
          const int16x8_t q0 = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(sp_cur)));
          const int16x8_t q1 = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(sp_cur + 16)));
          a0 = vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(q0)), 15);
          a1 = vcvtq_n_f32_s32(vmovl_s16(vget_high_s16(q0)), 15);
          a2 = vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(q1)), 15);
          a3 = vcvtq_n_f32_s32(vmovl_s16(vget_high_s16(q1)), 15);
          sp_cur += 32;
        } else {
          a0 = load_f32x4(sp_cur);
          a1 = load_f32x4(sp_cur + 16);
          a2 = load_f32x4(sp_cur + 32);
          a3 = load_f32x4(sp_cur + 48);
          sp_cur += 64;
        }
        const float32x4_t d0 = load_f32x4(dp_cur);
        const float32x4_t d1 = load_f32x4(dp_cur + 16);
        const float32x4_t d2 = load_f32x4(dp_cur + 32);
        const float32x4_t d3 = load_f32x4(dp_cur + 48);
        const float32x4_t r0 = madd(a0, vg, d0);
        vg = vaddq_f32(vg, vs);
        const float32x4_t r1 = madd(a1, vg, d1);
        vg = vaddq_f32(vg, vs);
        const float32x4_t r2 = madd(a2, vg, d2);
        vg = vaddq_f32(vg, vs);
        const float32x4_t r3 = madd(a3, vg, d3);
        vg = vaddq_f32(vg, vs);
        store_f32x4(dp_cur, r0);
        store_f32x4(dp_cur + 16, r1);
        store_f32x4(dp_cur + 32, r2);
        store_f32x4(dp_cur + 48, r3);
        dp_cur += 64;
      }
    } else {
      for (uint32_t b = 0; b < blocks; ++b) {
        float32x4_t a0, a1, a2, a3;
        if constexpr (kPcm16) {
          const int16x8_t q0 = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(sp_cur)));
          const int16x8_t q1 = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(sp_cur + 16)));
          a0 = vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(q0)), 15);
          a1 = vcvtq_n_f32_s32(vmovl_s16(vget_high_s16(q0)), 15);
          a2 = vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(q1)), 15);
          a3 = vcvtq_n_f32_s32(vmovl_s16(vget_high_s16(q1)), 15);
          sp_cur += 32;
        } else {
          a0 = load_f32x4(sp_cur);
          a1 = load_f32x4(sp_cur + 16);
          a2 = load_f32x4(sp_cur + 32);
          a3 = load_f32x4(sp_cur + 48);
          sp_cur += 64;
        }
        const float32x4_t r0 = vmulq_f32(a0, vg);
        vg = vaddq_f32(vg, vs);
        const float32x4_t r1 = vmulq_f32(a1, vg);
        vg = vaddq_f32(vg, vs);
        const float32x4_t r2 = vmulq_f32(a2, vg);
        vg = vaddq_f32(vg, vs);
        const float32x4_t r3 = vmulq_f32(a3, vg);
        vg = vaddq_f32(vg, vs);
        store_f32x4(dp_cur, r0);
        store_f32x4(dp_cur + 16, r1);
        store_f32x4(dp_cur + 32, r2);
        store_f32x4(dp_cur + 48, r3);
        dp_cur += 64;
      }
    }
    vst1q_f32(gv, vg);
#else
    for (uint32_t b = 0; b < blocks; ++b) {
      for (uint32_t v = 0; v < 4u; ++v) {
        float a[4];
        for (uint32_t k = 0; k < 4u; ++k) {
          if constexpr (kPcm16) {
            uint16_t raw;
            std::memcpy(&raw, sp_cur + k * 2u, 2);
            a[k] = float(int32_t(int16_t(__builtin_bswap16(raw)))) * (1.0f / 32768.0f);
          } else {
            a[k] = wd_detail::LoadF32(sp_cur + k * 4u);
          }
        }
        sp_cur += kPcm16 ? 8 : 16;
        for (uint32_t k = 0; k < 4u; ++k) {
          float res = a[k] * gv[k];
          if (accum != 0)
            res = res + wd_detail::LoadF32(dp_cur + k * 4u);
          wd_detail::StoreF32(dp_cur + k * 4u, res);
          gv[k] = gv[k] + sv[k];
        }
        dp_cur += 16;
      }
    }
#endif
  }

  while (count-- > 0u)
    step_scalar();
  return true;
}

}  // namespace wd_audio_mix

namespace n_839414D8 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix::Run<false, S>(ctx, base, s);
}
}  // namespace n_839414D8

namespace n_839437E0 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix::Run<true, S>(ctx, base, s);
}
}  // namespace n_839437E0

// sub_83940CD0 (mono float32 -> 6-ch 5.1 ramped mixer) & sub_839410E0 (stereo float32 -> 6-ch 5.1 2x6 matrix mixer)
namespace wd_audio_mix_6ch {

template <class S>
[[gnu::always_inline]] inline bool RunMono(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kWdAudioMix)) [[unlikely]] return false;
  const uint32_t params = ctx.r3.u32;
  if (!detail::Straight(params, 40u)) [[unlikely]] return false;

  const uint32_t src = wd_detail::Load32(base, params + 0u);
  const uint32_t dst = wd_detail::Load32(base, params + 4u);
  const uint32_t gain_ptr = wd_detail::Load32(base, params + 8u);
  const uint32_t step_ptr = wd_detail::Load32(base, params + 12u);
  const uint32_t frames = wd_detail::Load32(base, params + 20u);
  const int32_t accum = int32_t(wd_detail::Load32(base, params + 32u));

  if ((src & 3u) != 0u || (dst & 3u) != 0u) [[unlikely]] return false;
  if (!detail::Straight(gain_ptr, 24u)) [[unlikely]] return false;
  if (step_ptr != 0u && !detail::Straight(step_ptr, 24u)) [[unlikely]] return false;
  if (frames > 0x03FFFFFFu) [[unlikely]] return false;

  const uint32_t src_bytes = frames * 4u;
  const uint32_t dst_bytes = frames * 24u;
  if (frames != 0u) {
    if (!detail::Straight(src, src_bytes) || !detail::Straight(dst, dst_bytes)) [[unlikely]] return false;
    if (wd_detail::Overlap(dst, dst_bytes, src, src_bytes)) [[unlikely]] return false;
  }

  s.Hand(kWdAudioMix, frames);
  if (frames == 0u) return true;
  if (!s.Note(dst, dst_bytes)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, dst_bytes);

  alignas(16) float g[6], st[6];
  for (uint32_t c = 0; c < 6u; ++c) {
    const uint32_t gr = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr + c * 4u));
    std::memcpy(&g[c], &gr, 4);
    if (step_ptr != 0u) {
      const uint32_t sr = rex::ppc::QuietSingleBits(wd_detail::Load32(base, step_ptr + c * 4u));
      std::memcpy(&st[c], &sr, 4);
    } else {
      st[c] = 0.0f;
    }
  }

  const uint8_t* sp_cur = ::banjo::hot::Raw(base, src);
  uint8_t* dp_cur = ::banjo::hot::Raw(base, dst);
  ctx.fpscr.enableFlushMode();

#if defined(__aarch64__)
  auto load4 = [](const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); };
  auto store4 = [](uint8_t* p, float32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); };
  auto load2 = [](const uint8_t* p) { return vreinterpret_f32_u8(vrev32_u8(vld1_u8(p))); };
  auto store2 = [](uint8_t* p, float32x2_t v) { vst1_u8(p, vrev32_u8(vreinterpret_u8_f32(v))); };
#if defined(REX_VMX_FUSED_MADD)
  auto madd4 = [](float32x4_t a, float32x4_t b, float32x4_t c) { return vfmaq_f32(c, a, b); };
  auto madd2 = [](float32x2_t a, float32x2_t b, float32x2_t c) { return vfma_f32(c, a, b); };
#else
  auto madd4 = [](float32x4_t a, float32x4_t b, float32x4_t c) { return vaddq_f32(vmulq_f32(a, b), c); };
  auto madd2 = [](float32x2_t a, float32x2_t b, float32x2_t c) { return vadd_f32(vmul_f32(a, b), c); };
#endif
  float32x4_t vg03 = vld1q_f32(g);
  float32x2_t vg45 = vld1_f32(g + 4);
  const float32x4_t vs03 = vld1q_f32(st);
  const float32x2_t vs45 = vld1_f32(st + 4);

  uint32_t i = 0;
  if (accum != 0) {
    for (; i + 4u <= frames; i += 4u) {
      const float32x4_t sv = load4(sp_cur);
      sp_cur += 16;
      const float32x2_t sv_lo = vget_low_f32(sv);
      const float32x2_t sv_hi = vget_high_f32(sv);
      {
        const float32x4_t s4 = vdupq_laneq_f32(sv, 0);
        const float32x2_t s2 = vdup_lane_f32(sv_lo, 0);
        store4(dp_cur + 0u, madd4(s4, vg03, load4(dp_cur + 0u)));
        store2(dp_cur + 16u, madd2(s2, vg45, load2(dp_cur + 16u)));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      {
        const float32x4_t s4 = vdupq_laneq_f32(sv, 1);
        const float32x2_t s2 = vdup_lane_f32(sv_lo, 1);
        store4(dp_cur + 24u, madd4(s4, vg03, load4(dp_cur + 24u)));
        store2(dp_cur + 40u, madd2(s2, vg45, load2(dp_cur + 40u)));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      {
        const float32x4_t s4 = vdupq_laneq_f32(sv, 2);
        const float32x2_t s2 = vdup_lane_f32(sv_hi, 0);
        store4(dp_cur + 48u, madd4(s4, vg03, load4(dp_cur + 48u)));
        store2(dp_cur + 64u, madd2(s2, vg45, load2(dp_cur + 64u)));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      {
        const float32x4_t s4 = vdupq_laneq_f32(sv, 3);
        const float32x2_t s2 = vdup_lane_f32(sv_hi, 1);
        store4(dp_cur + 72u, madd4(s4, vg03, load4(dp_cur + 72u)));
        store2(dp_cur + 88u, madd2(s2, vg45, load2(dp_cur + 88u)));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      dp_cur += 96;
    }
    for (; i < frames; ++i) {
      const float sample = wd_detail::LoadF32(sp_cur);
      sp_cur += 4;
      store4(dp_cur, madd4(vdupq_n_f32(sample), vg03, load4(dp_cur)));
      store2(dp_cur + 16u, madd2(vdup_n_f32(sample), vg45, load2(dp_cur + 16u)));
      vg03 = vaddq_f32(vg03, vs03);
      vg45 = vadd_f32(vg45, vs45);
      dp_cur += 24;
    }
  } else {
    for (; i + 4u <= frames; i += 4u) {
      const float32x4_t sv = load4(sp_cur);
      sp_cur += 16;
      const float32x2_t sv_lo = vget_low_f32(sv);
      const float32x2_t sv_hi = vget_high_f32(sv);
      {
        store4(dp_cur + 0u, vmulq_f32(vdupq_laneq_f32(sv, 0), vg03));
        store2(dp_cur + 16u, vmul_f32(vdup_lane_f32(sv_lo, 0), vg45));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      {
        store4(dp_cur + 24u, vmulq_f32(vdupq_laneq_f32(sv, 1), vg03));
        store2(dp_cur + 40u, vmul_f32(vdup_lane_f32(sv_lo, 1), vg45));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      {
        store4(dp_cur + 48u, vmulq_f32(vdupq_laneq_f32(sv, 2), vg03));
        store2(dp_cur + 64u, vmul_f32(vdup_lane_f32(sv_hi, 0), vg45));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      {
        store4(dp_cur + 72u, vmulq_f32(vdupq_laneq_f32(sv, 3), vg03));
        store2(dp_cur + 88u, vmul_f32(vdup_lane_f32(sv_hi, 1), vg45));
        vg03 = vaddq_f32(vg03, vs03);
        vg45 = vadd_f32(vg45, vs45);
      }
      dp_cur += 96;
    }
    for (; i < frames; ++i) {
      const float sample = wd_detail::LoadF32(sp_cur);
      sp_cur += 4;
      store4(dp_cur, vmulq_f32(vdupq_n_f32(sample), vg03));
      store2(dp_cur + 16u, vmul_f32(vdup_n_f32(sample), vg45));
      vg03 = vaddq_f32(vg03, vs03);
      vg45 = vadd_f32(vg45, vs45);
      dp_cur += 24;
    }
  }
#else
  for (uint32_t i = 0; i < frames; ++i) {
    const float sample = wd_detail::LoadF32(sp_cur);
    sp_cur += 4;
    for (uint32_t c = 0; c < 6u; ++c) {
      float res = sample * g[c];
      if (accum != 0)
        res = res + wd_detail::LoadF32(dp_cur + c * 4u);
      wd_detail::StoreF32(dp_cur + c * 4u, res);
      g[c] = g[c] + st[c];
    }
    dp_cur += 24;
  }
#endif
  return true;
}

template <class S>
[[gnu::always_inline]] inline bool RunStereo(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  if (!On(kWdAudioMix)) [[unlikely]] return false;
  const uint32_t params = ctx.r3.u32;
  if (!detail::Straight(params, 40u)) [[unlikely]] return false;

  const uint32_t src = wd_detail::Load32(base, params + 0u);
  const uint32_t dst = wd_detail::Load32(base, params + 4u);
  const uint32_t gain_ptr = wd_detail::Load32(base, params + 8u);
  const uint32_t step_ptr = wd_detail::Load32(base, params + 12u);
  const uint32_t count = wd_detail::Load32(base, params + 20u);
  const int32_t accum = int32_t(wd_detail::Load32(base, params + 32u));

  if ((count & 1u) != 0u || (src & 3u) != 0u || (dst & 3u) != 0u) [[unlikely]] return false;
  if (!detail::Straight(gain_ptr, 48u)) [[unlikely]] return false;
  if (step_ptr != 0u && !detail::Straight(step_ptr, 48u)) [[unlikely]] return false;
  const uint32_t frames = count >> 1;
  if (frames > 0x03FFFFFFu) [[unlikely]] return false;

  const uint32_t src_bytes = frames * 8u;
  const uint32_t dst_bytes = frames * 24u;
  if (frames != 0u) {
    if (!detail::Straight(src, src_bytes) || !detail::Straight(dst, dst_bytes)) [[unlikely]] return false;
    if (wd_detail::Overlap(dst, dst_bytes, src, src_bytes)) [[unlikely]] return false;
  }

  s.Hand(kWdAudioMix, frames);
  if (frames == 0u) return true;
  if (!s.Note(dst, dst_bytes)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, dst_bytes);

  alignas(16) float gL[6], gR[6], stL[6], stR[6];
  for (uint32_t c = 0; c < 6u; ++c) {
    const uint32_t gl = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr + c * 8u));
    const uint32_t gr = rex::ppc::QuietSingleBits(wd_detail::Load32(base, gain_ptr + c * 8u + 4u));
    std::memcpy(&gL[c], &gl, 4);
    std::memcpy(&gR[c], &gr, 4);
    if (step_ptr != 0u) {
      const uint32_t sl = rex::ppc::QuietSingleBits(wd_detail::Load32(base, step_ptr + c * 8u));
      const uint32_t sr = rex::ppc::QuietSingleBits(wd_detail::Load32(base, step_ptr + c * 8u + 4u));
      std::memcpy(&stL[c], &sl, 4);
      std::memcpy(&stR[c], &sr, 4);
    } else {
      stL[c] = 0.0f;
      stR[c] = 0.0f;
    }
  }

  const uint8_t* sp_cur = ::banjo::hot::Raw(base, src);
  uint8_t* dp_cur = ::banjo::hot::Raw(base, dst);
  ctx.fpscr.enableFlushMode();

#if defined(__aarch64__)
  auto load4 = [](const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); };
  auto store4 = [](uint8_t* p, float32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); };
  auto load2 = [](const uint8_t* p) { return vreinterpret_f32_u8(vrev32_u8(vld1_u8(p))); };
  auto store2 = [](uint8_t* p, float32x2_t v) { vst1_u8(p, vrev32_u8(vreinterpret_u8_f32(v))); };
  float32x4_t vgL03 = vld1q_f32(gL);
  float32x4_t vgR03 = vld1q_f32(gR);
  float32x2_t vgL45 = vld1_f32(gL + 4);
  float32x2_t vgR45 = vld1_f32(gR + 4);
  const float32x4_t vsL03 = vld1q_f32(stL);
  const float32x4_t vsR03 = vld1q_f32(stR);
  const float32x2_t vsL45 = vld1_f32(stL + 4);
  const float32x2_t vsR45 = vld1_f32(stR + 4);

  if (accum != 0) {
    for (uint32_t i = 0; i < frames; ++i) {
      const float32x2_t lr = load2(sp_cur);
      sp_cur += 8;
      const float32x4_t L4 = vdupq_lane_f32(lr, 0);
      const float32x4_t R4 = vdupq_lane_f32(lr, 1);
      const float32x2_t L2 = vdup_lane_f32(lr, 0);
      const float32x2_t R2 = vdup_lane_f32(lr, 1);
      float32x4_t r03 = vfmaq_f32(load4(dp_cur), L4, vgL03);
      r03 = vfmaq_f32(r03, R4, vgR03);
      float32x2_t r45 = vfma_f32(load2(dp_cur + 16u), L2, vgL45);
      r45 = vfma_f32(r45, R2, vgR45);
      store4(dp_cur, r03);
      store2(dp_cur + 16u, r45);
      vgL03 = vaddq_f32(vgL03, vsL03);
      vgR03 = vaddq_f32(vgR03, vsR03);
      vgL45 = vadd_f32(vgL45, vsL45);
      vgR45 = vadd_f32(vgR45, vsR45);
      dp_cur += 24;
    }
  } else {
    for (uint32_t i = 0; i < frames; ++i) {
      const float32x2_t lr = load2(sp_cur);
      sp_cur += 8;
      const float32x4_t L4 = vdupq_lane_f32(lr, 0);
      const float32x4_t R4 = vdupq_lane_f32(lr, 1);
      const float32x2_t L2 = vdup_lane_f32(lr, 0);
      const float32x2_t R2 = vdup_lane_f32(lr, 1);
      const float32x4_t r03 = vfmaq_f32(vmulq_f32(L4, vgL03), R4, vgR03);
      const float32x2_t r45 = vfma_f32(vmul_f32(L2, vgL45), R2, vgR45);
      store4(dp_cur, r03);
      store2(dp_cur + 16u, r45);
      vgL03 = vaddq_f32(vgL03, vsL03);
      vgR03 = vaddq_f32(vgR03, vsR03);
      vgL45 = vadd_f32(vgL45, vsL45);
      vgR45 = vadd_f32(vgR45, vsR45);
      dp_cur += 24;
    }
  }
#else
  for (uint32_t i = 0; i < frames; ++i) {
    const float L = wd_detail::LoadF32(sp_cur);
    const float R = wd_detail::LoadF32(sp_cur + 4);
    sp_cur += 8;
    for (uint32_t c = 0; c < 6u; ++c) {
      float res = L * gL[c];
      if (accum != 0)
        res = res + wd_detail::LoadF32(dp_cur + c * 4u);
      res = res + R * gR[c];
      wd_detail::StoreF32(dp_cur + c * 4u, res);
      gL[c] = gL[c] + stL[c];
      gR[c] = gR[c] + stR[c];
    }
    dp_cur += 24;
  }
#endif
  return true;
}

}  // namespace wd_audio_mix_6ch

namespace n_83940CD0 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix_6ch::RunMono<S>(ctx, base, s);
}
}  // namespace n_83940CD0

namespace n_839410E0 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix_6ch::RunStereo<S>(ctx, base, s);
}
}  // namespace n_839410E0

// Wave 31: IEEE 802.3 CRC32 (poly 0xEDB88320, LUT @ 0x83FF27A0) using ARMv8 hardware crc32 instructions.
namespace n_82545200 {
template <class S>
[[gnu::always_inline]] inline bool Compute(uint8_t* base, uint32_t ptr, int32_t len, S& s, uint64_t& out_r3) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  if (len <= 0) {
    s.Hand(kWdHashLookup, 0);
    out_r3 = 0ull;  // l_r11.s64 = -1; ~l_r11.u64 = 0
    return true;
  }
  const uint32_t n = uint32_t(len);
  if (!detail::Straight(ptr, n)) [[unlikely]] return false;
  s.Hand(kWdHashLookup, n);
#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
  const uint8_t* p = ::banjo::hot::Raw(base, ptr);
  uint32_t crc = 0xFFFFFFFFu;
  uint32_t rem = n;
  while (rem >= 8u) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    crc = __crc32d(crc, v);
    p += 8;
    rem -= 8u;
  }
  if (rem >= 4u) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    crc = __crc32w(crc, v);
    p += 4;
    rem -= 4u;
  }
  if (rem >= 2u) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    crc = __crc32h(crc, v);
    p += 2;
    rem -= 2u;
  }
  if (rem != 0u) {
    crc = __crc32b(crc, *p);
  }
  // Loop zero-extends 32-bit LUT result into r11.u64; PPC `not r3, r11` sets upper 32 bits to 0xFFFFFFFF.
  out_r3 = ~uint64_t(crc);
  return true;
#else
  return false;
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(base, ctx.r3.u32, ctx.r4.s32, s, ctx.r3.u64);
}
}  // namespace n_82545200

// Wave 31: XDK memmove (234 direct callers; replaces scalar backward overlap loop with std::memmove).
namespace n_838C82D0 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  if (!On(kMemcpy)) [[unlikely]] return false;
  const uint32_t dst = ctx.r3.u32;
  const uint32_t src = ctx.r4.u32;
  const uint32_t n = ctx.r5.u32;
  if (dst == src || n == 0u) {
    s.Hand(kMemcpy, 0);
    return true;
  }
  if (!detail::Straight(dst, n) || !detail::Straight(src, n)) [[unlikely]] return false;
  s.Hand(kMemcpy, n);
  if (!s.Note(dst, n)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, n);
  std::memmove(::banjo::hot::Raw(base, dst), ::banjo::hot::Raw(base, src), n);
  return true;
}
}  // namespace n_838C82D0

// Wave 31: 128-byte unaligned VMX block copy loop (#28 in hot_functions.txt).
namespace n_838EFB80 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  if (!On(kMemcpy)) [[unlikely]] return false;
  const uint32_t dst = ctx.r3.u32;
  const uint32_t src = ctx.r4.u32;
  const uint32_t n = ctx.r5.u32;
  if (n < 128u) {
    s.Hand(kMemcpy, 0);
    return true;
  }
  if ((dst & 15u) != 0u) [[unlikely]] return false;
  const uint32_t total = n & ~127u;
  if (!detail::Straight(dst, total) || !detail::Straight(src, total)) [[unlikely]] return false;
  if (wd_detail::Overlap(dst, total, src, total)) [[unlikely]] return false;
  s.Hand(kMemcpy, total);
  if (!s.Note(dst, total)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, total);
  std::memcpy(::banjo::hot::Raw(base, dst), ::banjo::hot::Raw(base, src), total);
  ctx.r3.u64 += total;
  ctx.r4.u64 += total;
  ctx.r5.u64 -= total;
  return true;
}
}  // namespace n_838EFB80
