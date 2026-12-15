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
namespace n_83952C98 {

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
namespace n_83956330 {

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
namespace n_828229C0 {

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
namespace n_82532B00 {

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
  ctx.lr = 0x82532B2Cu;
  C::sub_8252F190(ctx, base, s);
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
namespace n_82434650 {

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
namespace n_8252B8F8 {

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
  ctx.lr = kInterleave ? 0x83A16594u : 0x83A1665Cu;
  C::sub_83A10F28(ctx, base, s);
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
      ctx.lr = kInterleave ? 0x83A16604u : 0x83A166CCu;
      C::sub_83AEEEE0(ctx, base, s);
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

namespace n_83A16550 {
template <class C, class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return audio_deint::TransposeAudio<true, C, S>(ctx, base, s);
}
}  // namespace n_8398BAB8

namespace n_83A16618 {
template <class C, class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return audio_deint::TransposeAudio<false, C, S>(ctx, base, s);
}
}  // namespace n_8398BB80

// sub_8241A750 - XDK vectorized XMemSet: r3 = dst, r4 = fill_byte, r5 = n.
// Saves r29-r31 & lr at [r1-32, r1-4), leaves r3/r29/r30/r31 untouched, fills [dst, dst+n) with r4.u8.
namespace n_8242A788 {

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

namespace n_839CC760 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix::Run<false, S>(ctx, base, s);
}
}  // namespace n_839414D8

namespace n_839CEA68 {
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

namespace n_839CBF58 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix_6ch::RunMono<S>(ctx, base, s);
}
}  // namespace n_83940CD0

namespace n_839CC368 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return wd_audio_mix_6ch::RunStereo<S>(ctx, base, s);
}
}  // namespace n_839410E0

// Wave 31: IEEE 802.3 CRC32 (poly 0xEDB88320, LUT @ 0x83FF27A0) using ARMv8 hardware crc32 instructions.
namespace n_82555478 {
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
namespace n_839535C0 {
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
namespace n_8397AE50 {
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

// Wave 32: AABB vs N-Plane frustum culling (sub_836C1520, pure leaf; eliminates 54 VMX spills & red-zone stvx128s).
// Returns 0 = inside all planes, 1 = intersects >=1 plane, 2 = outside >=1 plane (early exit).

// Wave 32: Stereo interleaved int16 -> float32 fixed-point 32.32 linear resampler (sub_839479D0).
// Eliminates 16 VectorMaskL shuffle-table loads + 80 ctx reg spills per 8 stereo frames on XT@83939668.
namespace n_839D2B18 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  if (!On(kWdAudioMix)) [[unlikely]] return false;
#if defined(__aarch64__)
  const uint32_t src_va = ctx.r3.u32;
  const uint32_t dst_va = ctx.r4.u32;
  const uint32_t out_samples = ctx.r5.u32;
  const uint32_t phase_va = ctx.r6.u32;
  const double step = ctx.f1.f64;
  if (out_samples == 0u || (out_samples & 1u) != 0u || out_samples > 131072u) [[unlikely]] return false;
  if (!std::isfinite(step) || step < 0.0 || step >= 4096.0) [[unlikely]] return false;
  if (!detail::Straight(phase_va, 4u)) [[unlikely]] return false;
  ctx.fpscr.disableFlushMode();
  const float phase_f = wd_detail::LoadF32(::banjo::hot::Raw(base, phase_va));
  if (!std::isfinite(phase_f) || phase_f < 0.0f || phase_f >= 4096.0f) [[unlikely]] return false;
  const uint64_t step_fp = uint64_t(int64_t(step * 4294967296.0));
  const uint64_t phase0 = uint64_t(int64_t(double(phase_f) * 4294967296.0));
  const uint32_t out_frames = out_samples >> 1;
  const uint64_t last_acc = phase0 + uint64_t(out_frames - 1u) * step_fp;
  const uint64_t final_acc = last_acc + step_fp;
  const uint64_t last_idx = last_acc >> 32;
  if (last_idx > 0x0FFFFFFEu || (final_acc >> 32) > 0x1FFFFFFFu) [[unlikely]] return false;
  const uint32_t src_bytes = uint32_t((last_idx + 2ull) * 4ull);
  const uint32_t dst_bytes = out_frames * 8u;
  if (!detail::Straight(src_va, src_bytes) || !detail::Straight(dst_va, dst_bytes)) [[unlikely]] return false;
  if (wd_detail::Overlap(dst_va, dst_bytes, src_va, src_bytes) ||
      wd_detail::Overlap(dst_va, dst_bytes, phase_va, 4u) ||
      wd_detail::Overlap(phase_va, 4u, src_va, src_bytes)) [[unlikely]]
    return false;
  s.Hand(kWdAudioMix, out_frames);
  if (!s.Note(dst_va, dst_bytes) || !s.Note(phase_va, 4u)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst_va, dst_bytes);
  ::banjo::hot::Card(base, phase_va, 4u);
  const uint8_t* const sp = ::banjo::hot::Raw(base, src_va);
  uint8_t* dp = ::banjo::hot::Raw(base, dst_va);
  uint64_t acc = phase0;
  ctx.fpscr.enableFlushMode();
  uint32_t i = 0u;
  for (; i + 2u <= out_frames; i += 2u, dp += 16) {
    const uint64_t a0 = acc;
    const uint64_t a1 = a0 + step_fp;
    acc = a1 + step_fp;
    const uint32x2_t p0 = vreinterpret_u32_u8(vrev16_u8(vld1_u8(sp + size_t(a0 >> 32) * 4u)));
    const uint32x2_t p1 = vreinterpret_u32_u8(vrev16_u8(vld1_u8(sp + size_t(a1 >> 32) * 4u)));
    const int16x4_t s0_16 = vreinterpret_s16_u32(vzip1_u32(p0, p1));
    const int16x4_t s1_16 = vreinterpret_s16_u32(vzip2_u32(p0, p1));
    const float32x4_t s0 = vcvtq_n_f32_s32(vmovl_s16(s0_16), 15);
    const float32x4_t s1 = vcvtq_n_f32_s32(vmovl_s16(s1_16), 15);
    const uint32_t f0 = uint32_t(a0) >> 1;
    const uint32_t f1 = uint32_t(a1) >> 1;
    const uint32x4_t fw = vcombine_u32(vdup_n_u32(f0), vdup_n_u32(f1));
    const float32x4_t frac = vcvtq_n_f32_u32(fw, 31);
    const float32x4_t out = vfmaq_f32(s0, vsubq_f32(s1, s0), frac);
    vst1q_u8(dp, vrev32q_u8(vreinterpretq_u8_f32(out)));
  }
  if (i < out_frames) {
    const uint64_t a0 = acc;
    acc = a0 + step_fp;
    const int16x4_t p0 = vreinterpret_s16_u8(vrev16_u8(vld1_u8(sp + size_t(a0 >> 32) * 4u)));
    const float32x4_t sf = vcvtq_n_f32_s32(vmovl_s16(p0), 15);
    const float32x2_t s0 = vget_low_f32(sf);
    const float32x2_t s1 = vget_high_f32(sf);
    const float32x2_t frac = vcvt_n_f32_u32(vdup_n_u32(uint32_t(a0) >> 1), 31);
    const float32x2_t out = vfma_f32(s0, vsub_f32(s1, s0), frac);
    vst1_u8(dp, vrev32_u8(vreinterpret_u8_f32(out)));
  }
  ctx.fpscr.disableFlushMode();
  const float rem_phase = float(double(uint32_t(acc)) * 0x1.0p-32);  // exact 0x3DF0000000000000ull
  wd_detail::StoreF32(::banjo::hot::Raw(base, phase_va), rem_phase);
  const int32_t byte_diff = int32_t(uint32_t(acc >> 32) << 2);
  ctx.r3.s64 = int64_t(byte_diff >> 1);
  return true;
#else
  return false;
#endif
}
}  // namespace n_839479D0

// Wave 32: 6-channel (5.1) interleaved float32 linear resampler with history buffer (sub_83945010).
namespace n_839D0158 {
template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext& __restrict ctx, uint8_t* base, uint32_t state_va, S& s) {
  if (!On(kWdAudioMix)) [[unlikely]] return false;
#if defined(__aarch64__)
  if (!detail::Straight(state_va, 40u)) [[unlikely]] return false;
  const uint8_t* st_raw = ::banjo::hot::Raw(base, state_va);
  const uint32_t src_va = wd_detail::Load32(base, state_va + 0u);
  const uint32_t dst_va = wd_detail::Load32(base, state_va + 4u);
  const uint32_t hist_base = wd_detail::Load32(base, state_va + 8u);
  const uint32_t src_samples = wd_detail::Load32(base, state_va + 24u);
  const uint32_t dst_samples = wd_detail::Load32(base, state_va + 28u);
  const int32_t src_pos_init = int32_t(wd_detail::Load32(base, state_va + 36u));
  if (dst_samples == 0u || (dst_samples % 6u) != 0u || dst_samples > 196608u) [[unlikely]] return false;
  if (src_samples > 0x01000000u || (src_samples % 6u) != 0u) [[unlikely]] return false;
  if (src_pos_init < -6 || (src_pos_init % 6) != 0) [[unlikely]] return false;
  ctx.fpscr.disableFlushMode();
  float frac = wd_detail::LoadF32(st_raw + 12u);
  const float step = wd_detail::LoadF32(st_raw + 16u);
  if (!std::isfinite(step) || step < 0.0f || step >= 4096.0f || !std::isfinite(frac) || frac < 0.0f || frac >= 2.0f)
      [[unlikely]]
    return false;
  const int32_t int_step = int32_t(step);
  const float frac_step = float(double(step) - double(float(int_step)));
  const int32_t stride = int_step * 6;
  const uint32_t out_frames = dst_samples / 6u;
  const int64_t raw_wraps = int64_t(double(frac) + double(out_frames - 1u) * double(frac_step)) + 2ll;
  const int64_t max_wraps =
      (frac_step == 0.0f) ? ((frac >= 1.0f) ? 1ll : 0ll)
                          : (raw_wraps < int64_t(out_frames) ? raw_wraps : int64_t(out_frames));
  const int64_t max_pos = int64_t(src_pos_init) + (int64_t(out_frames - 1u) * int64_t(int_step) + max_wraps) * 6ll;
  if (max_pos > 0x02000000ll || (src_samples == 0u && max_pos >= 6ll)) [[unlikely]] return false;
  const uint32_t hist_bytes = 72u;  // hist_base[0..17]: hist_mid = hist_base + 48 (+12 floats), uses [-12..+5]
  const uint32_t dst_bytes = dst_samples * 4u;
  const int64_t pos_end = (max_pos + 6ll > 0ll) ? (max_pos + 6ll) : 0ll;
  const uint32_t src_need_floats = uint32_t(int64_t(src_samples) > pos_end ? int64_t(src_samples) : pos_end);
  const uint32_t src_bytes = (src_samples == 0u) ? 0u : (src_need_floats * 4u);
  if (!detail::Straight(hist_base, hist_bytes) || !detail::Straight(dst_va, dst_bytes)) [[unlikely]] return false;
  if (src_bytes > 0u && !detail::Straight(src_va, src_bytes)) [[unlikely]] return false;
  if (wd_detail::Overlap(dst_va, dst_bytes, hist_base, hist_bytes) ||
      wd_detail::Overlap(dst_va, dst_bytes, state_va, 40u) ||
      (src_bytes > 0u && (wd_detail::Overlap(dst_va, dst_bytes, src_va, src_bytes) ||
                          wd_detail::Overlap(hist_base, hist_bytes, src_va, src_bytes)))) [[unlikely]]
    return false;
  s.Hand(kWdAudioMix, out_frames);
  if (!s.Note(dst_va, dst_bytes) || !s.Note(hist_base, hist_bytes) || !s.Note(state_va + 12u, 28u)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, dst_va, dst_bytes);
  ::banjo::hot::Card(base, hist_base, hist_bytes);
  ::banjo::hot::Card(base, state_va + 12u, 28u);

  const uint8_t* const sp = ::banjo::hot::Raw(base, src_va);
  uint8_t* dp = ::banjo::hot::Raw(base, dst_va);
  uint8_t* const hmid = ::banjo::hot::Raw(base, hist_base) + 48;
  auto load4 = [](const uint8_t* p) -> float32x4_t {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
  };
  auto load2 = [](const uint8_t* p) -> float32x2_t {
    return vreinterpret_f32_u8(vrev32_u8(vld1_u8(p)));
  };
  auto store4 = [](uint8_t* p, float32x4_t v) {
    vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v)));
  };
  auto store2 = [](uint8_t* p, float32x2_t v) {
    vst1_u8(p, vrev32_u8(vreinterpret_u8_f32(v)));
  };

  if (src_samples != 0u) {
    const uint32x4_t c03 = wd_detail::CopyFloat32BitsAny4(vreinterpretq_u32_u8(vld1q_u8(sp)));
    vst1q_u8(hmid, vreinterpretq_u8_u32(c03));
    uint32_t c4, c5;
    std::memcpy(&c4, sp + 16, 4);
    std::memcpy(&c5, sp + 20, 4);
    c4 = wd_detail::CopyFloat32BitsAny(c4);
    c5 = wd_detail::CopyFloat32BitsAny(c5);
    std::memcpy(hmid + 16, &c4, 4);
    std::memcpy(hmid + 20, &c5, 4);
  }

  int32_t pos = src_pos_init;
  uint32_t out_idx = 0u;
  while (out_idx < dst_samples && pos < 6) {
    const uint8_t* p0 = hmid + intptr_t(pos - 6) * 4;
    const uint8_t* p1 = hmid + intptr_t(pos) * 4;
    const float32x4_t a03 = load4(p0), b03 = load4(p1);
    const float32x2_t a45 = load2(p0 + 16), b45 = load2(p1 + 16);
    const float32x4_t vf4 = vdupq_n_f32(frac);
    const float32x2_t vf2 = vdup_n_f32(frac);
    store4(dp, vfmaq_f32(a03, vsubq_f32(b03, a03), vf4));
    store2(dp + 16, vfma_f32(a45, vsub_f32(b45, a45), vf2));
    dp += 24;
    out_idx += 6u;
    pos += stride;
    frac = float(double(frac) + double(frac_step));
    if (frac >= 1.0f) {
      frac = float(double(frac) - 1.0);
      pos += 6;
    }
  }
  while (out_idx < dst_samples) {
    const uint8_t* p0 = sp + size_t(pos - 6) * 4u;
    const uint8_t* p1 = sp + size_t(pos) * 4u;
    const float32x4_t a03 = load4(p0), b03 = load4(p1);
    const float32x2_t a45 = load2(p0 + 16), b45 = load2(p1 + 16);
    const float32x4_t vf4 = vdupq_n_f32(frac);
    const float32x2_t vf2 = vdup_n_f32(frac);
    store4(dp, vfmaq_f32(a03, vsubq_f32(b03, a03), vf4));
    store2(dp + 16, vfma_f32(a45, vsub_f32(b45, a45), vf2));
    dp += 24;
    out_idx += 6u;
    pos += stride;
    frac = float(double(frac) + double(frac_step));
    if (frac >= 1.0f) {
      frac = float(double(frac) - 1.0);
      pos += 6;
    }
  }

  const int32_t min_end = int32_t(src_samples) - 6;
  if (pos < min_end)
    pos = min_end;
  const int32_t new_pos = pos - int32_t(src_samples);
  wd_detail::StoreF32(::banjo::hot::Raw(base, state_va + 12u), frac);
  wd_detail::Store32(base, state_va + 36u, uint32_t(new_pos));

  const int32_t neg_src = -int32_t(src_samples);
  for (int32_t k = new_pos - 6; k < 0; ++k) {
    if (k < -12)
      continue;  // unreachable because pos >= src_samples - 6 => new_pos >= -6 => k >= -12
    const uint8_t* from = (k < neg_src) ? (hmid + intptr_t(k + int32_t(src_samples)) * 4)
                                        : (sp + size_t(k + int32_t(src_samples)) * 4u);
    uint32_t raw_be;
    std::memcpy(&raw_be, from, 4);
    raw_be = wd_detail::CopyFloat32BitsAny(raw_be);
    std::memcpy(hmid + intptr_t(k) * 4, &raw_be, 4);
  }
  return true;
#else
  return false;
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Run(ctx, base, ctx.r3.u32, s);
}
}  // namespace n_83945010

// ============================================================================
// Wave 33: 100% bit-exact pure-code AArch64/NEON hand-natives
// ============================================================================

// Wave 33: XMemCpy (sub_838E3810; 43+ callers incl. audio n_8392A218/n_8392B900 & streaming).
namespace n_8396EAE0 {
template <class S>
[[gnu::always_inline]] inline bool Run(uint8_t* base, uint32_t dst, uint32_t src, uint32_t len, S& s) {
  if (!On(kMemcpy)) [[unlikely]] return false;
  if (len == 0u) {
    s.Hand(kMemcpy, 0u);
    return true;
  }
  if (!detail::Straight(dst, len) || !detail::Straight(src, len) || wd_detail::Overlap(dst, len, src, len)) [[unlikely]]
    return false;
  s.Hand(kMemcpy, len);
  if (!s.Note(dst, len)) [[unlikely]] return true;
  ::banjo::hot::Card(base, dst, len);
  uint8_t* d = ::banjo::hot::Raw(base, dst);
  const uint8_t* p = ::banjo::hot::Raw(base, src);
  if (len <= 64u)
    detail::CopySmall(d, p, len);
  else if (len <= 128u)
    detail::CopyMedium(d, p, len);
  else
    std::memcpy(d, p, len);
  return true;
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Run(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, s);
}
}  // namespace n_838E3810

// Wave 33: Pure-leaf AABB-vs-Frustum visibility test (sub_8241F768; inlined in n_8241F828.h).

// Wave 33: Pure-leaf LZ77/deflate longest_match (sub_82424E48, Rank #2 overall; inlined in n_82424F90 & n_82425208).
namespace n_82434DF0 {
template <class S>
[[gnu::always_inline]] inline bool Run(uint8_t* base, uint32_t s_va, uint32_t cur_match, uint32_t chain_len, S& s) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  if (chain_len == 0u) {
    s.Hand(kWdHashLookup, 0u);
    return true;
  }
  if (!detail::Straight(s_va, 320000u)) [[unlikely]] return false;
  uint8_t* const sp = ::banjo::hot::Raw(base, s_va);
  const uint32_t strstart = wd_detail::Load32(base, s_va + 340u);
  uint32_t best_len = wd_detail::Load32(base, s_va + 28u);
  const uint32_t lookahead = wd_detail::Load32(base, s_va + 36u);
  const uint32_t nice_match = wd_detail::Load32(base, s_va + 16u);
  if (strstart > 65536u || lookahead > 4096u || best_len == 0u || best_len > lookahead || cur_match > 65535u) [[unlikely]]
    return false;
  s.Hand(kWdHashLookup, chain_len);
  if (!s.Note(s_va, 364u)) [[unlikely]] return true;
  const uint8_t* const win = sp + 364;
  const uint8_t* const scan = win + strstart;
  const uint8_t scan0 = scan[0];
  const uint8_t scan1 = scan[1];
  uint8_t scan_end1 = scan[best_len - 1u];
  uint8_t scan_end = scan[best_len];
  bool wrote = false;
  do {
    const uint8_t* const m = win + cur_match;
    --chain_len;
    if (m[best_len - 1u] == scan_end1 && m[best_len] == scan_end && m[0] == scan0 && m[1] == scan1) {
      // Original skips byte index 2 (guaranteed by 3-byte hash) and compares from index 3 up to lookahead - 1.
      uint32_t len = 3u;
      while (len + 8u <= lookahead) {
        uint64_t a, b;
        std::memcpy(&a, scan + len, 8);
        std::memcpy(&b, m + len, 8);
        if (a != b) {
          len += uint32_t(__builtin_ctzll(a ^ b) >> 3);
          goto wd_lm_matched;
        }
        len += 8u;
      }
      while (len < lookahead && scan[len] == m[len])
        ++len;
    wd_lm_matched:
      if (len < 34u) {
        const uint32_t off = (len + 47u) << 2;
        uint32_t cur_be;
        std::memcpy(&cur_be, sp + off, 4);
        if (cur_be == 0u) {
          const uint32_t v = __builtin_bswap32(cur_match + 1u);
          std::memcpy(sp + off, &v, 4);
          wrote = true;
        }
      }
      if (len > best_len) {
        best_len = len;
        const uint32_t len_be = __builtin_bswap32(len);
        const uint32_t m_be = __builtin_bswap32(cur_match);
        std::memcpy(sp + 28, &len_be, 4);
        std::memcpy(sp + 184, &m_be, 4);
        wrote = true;
        if (len == lookahead || len >= nice_match)
          break;
        uint16_t lim_be;
        std::memcpy(&lim_be, sp + ((cur_match + 94389u) << 1), 2);
        if (len > uint32_t(__builtin_bswap16(lim_be)))
          break;
        scan_end1 = scan[len - 1u];
        scan_end = scan[len];
      }
    }
    uint16_t next_be;
    std::memcpy(&next_be, sp + ((cur_match + 43190u) << 1), 2);
    cur_match = __builtin_bswap16(next_be);
  } while (chain_len != 0u);
  if (wrote)
    ::banjo::hot::Card(base, s_va, 364u);
  return true;
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Run(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, s);
}
}  // namespace n_82424E48

// Wave 33: Pure-leaf binary search over sorted 8-byte {BE u16 key, ...} entries (sub_836ED278, Rank #61).
namespace n_8377A9B8 {
template <class S>
[[gnu::always_inline]] inline bool Compute(uint8_t* base, uint32_t table_va, uint32_t key_va, uint32_t idx, S& s,
                                           uint64_t& out_r3) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  const uint32_t slot = table_va + (idx << 3);
  if (!detail::Straight(slot, 36u) || !detail::Straight(key_va, 2u)) [[unlikely]] return false;
  const uint32_t ptr = wd_detail::Load32(base, slot + 28u);
  const uint32_t n = (wd_detail::Load32(base, slot + 32u) >> 14) & 0x3FFFFu;
  s.Hand(kWdHashLookup, n);
  if (n == 0u) {
    out_r3 = uint64_t(ptr);
    return true;
  }
  if (!detail::Straight(ptr, n * 8u)) [[unlikely]] return false;
  uint16_t target_be;
  std::memcpy(&target_be, ::banjo::hot::Raw(base, key_va), 2);
  const uint16_t target = __builtin_bswap16(target_be);
  const uint8_t* const p = ::banjo::hot::Raw(base, ptr);
  uint32_t lo = 0u, rem = n;
  while (rem > 0u) {
    const uint32_t half = rem >> 1;
    uint16_t k_be;
    std::memcpy(&k_be, p + (lo + half) * 8u, 2);
    if (__builtin_bswap16(k_be) < target) {
      lo += half + 1u;
      rem -= half + 1u;
    } else {
      rem = half;
    }
  }
  out_r3 = uint64_t(ptr + lo * 8u);
  return true;
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, s, ctx.r3.u64);
}
}  // namespace n_836ED278

// Wave 33: Entity/asset CRC32 + binary-search lookup (sub_836ED490, Rank #6 overall; inlined in n_836FBBD8.h).
namespace n_8377ABD0 {
template <class S>
[[gnu::always_inline]] inline bool Compute(uint8_t* base, uint32_t table_va, uint64_t key64, uint32_t field_idx,
                                           uint32_t out_va, S& s, uint64_t& out_r3) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
  if (!detail::Straight(table_va, 28u) || !detail::Straight(out_va, 2u)) [[unlikely]] return false;
  const uint32_t base_ptr = wd_detail::Load32(base, table_va + 12u);
  const uint32_t n = (wd_detail::Load32(base, table_va + 16u) >> 14) & 0x3FFFFu;
  if (n > 0u && !detail::Straight(base_ptr, n * 8u)) [[unlikely]] return false;
  if (field_idx > 1u) [[unlikely]] return false;
  s.Hand(kWdHashLookup, n);
  if (!s.Note(out_va, 2u)) [[unlikely]] return true;
  uint8_t* const out_p = ::banjo::hot::Raw(base, out_va);
  const uint16_t zero = 0u;
  std::memcpy(out_p, &zero, 2);
  ::banjo::hot::Card(base, out_va, 2u);
  const uint32_t crc = ~__crc32d(0xFFFFFFFFu, __builtin_bswap64(key64));
  const uint8_t* const p = ::banjo::hot::Raw(base, base_ptr);
  uint32_t lo = 0u, rem = n;
  while (rem > 0u) {
    const uint32_t half = rem >> 1;
    uint32_t h_be;
    std::memcpy(&h_be, p + (lo + half) * 8u, 4);
    if (__builtin_bswap32(h_be) < crc) {
      lo += half + 1u;
      rem -= half + 1u;
    } else {
      rem = half;
    }
  }
  if (lo == n) {
    out_r3 = 0ull;
    return true;
  }
  uint32_t hit_be;
  std::memcpy(&hit_be, p + lo * 8u, 4);
  if (__builtin_bswap32(hit_be) != crc) {
    out_r3 = 0ull;
    return true;
  }
  bool collision = false;
  if (lo + 1u < n) {
    uint32_t next_be;
    std::memcpy(&next_be, p + (lo + 1u) * 8u, 4);
    collision = (__builtin_bswap32(next_be) == crc);
  }
  if (!collision) {
    std::memcpy(out_p, p + lo * 8u + ((field_idx + 2u) << 1), 2);
    out_r3 = 1ull;
    return true;
  }
  const uint32_t col_ptr = wd_detail::Load32(base, table_va + 20u);
  const uint32_t col_n = (wd_detail::Load32(base, table_va + 24u) >> 14) & 0x3FFFFu;
  if (col_n == 0u) {
    out_r3 = 0ull;
    return true;
  }
  if (!detail::Straight(col_ptr, col_n * 16u)) [[unlikely]] return false;
  const uint8_t* cp = ::banjo::hot::Raw(base, col_ptr);
  const uint64_t key_be = __builtin_bswap64(key64);
  for (uint32_t k = 0u; k < col_n; ++k, cp += 16) {
    uint64_t k_be;
    std::memcpy(&k_be, cp, 8);
    if (k_be == key_be) {
      std::memcpy(out_p, cp + ((field_idx + 4u) << 1), 2);
      out_r3 = 1ull;
      return true;
    }
  }
  out_r3 = 0ull;
  return true;
#else
  (void)base;
  (void)table_va;
  (void)key64;
  (void)field_idx;
  (void)out_va;
  (void)s;
  (void)out_r3;
  return false;
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(base, ctx.r3.u32, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32, s, ctx.r3.u64);
}
}  // namespace n_836ED490

// Wave 33: Xbox 360 LZX Decompressor fast interior kernels (sub_838F91D0 Aligned #1 & sub_838F8A68 Verbatim #16).
namespace wd_lzx {
[[gnu::always_inline]] inline int16_t LoadI16Be(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return int16_t(__builtin_bswap16(v));
}

[[gnu::always_inline]] inline uint32_t LoadU32Be(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

[[gnu::always_inline]] inline void StoreU32Be(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}

template <bool kAligned, class S>
[[gnu::always_inline]] inline bool RunFast(uint8_t* base, uint32_t ctx_va, int32_t bufpos, int32_t amount, S& s,
                                           uint64_t& out_r3) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  if (amount <= 0 || bufpos < 0 || !detail::Straight(ctx_va, 12300u)) [[unlikely]] return false;
  uint8_t* const cp = ::banjo::hot::Raw(base, ctx_va);
  const uint32_t window_va = LoadU32Be(cp + 0);
  const uint32_t window_mask = LoadU32Be(cp + 8);
  const uint32_t win_size = window_mask + 1u;
  if (win_size == 0u || (window_mask & win_size) != 0u || win_size > 0x04000000u) [[unlikely]] return false;
  const int64_t endpos64 = int64_t(bufpos) + int64_t(amount);
  if (endpos64 <= 0ll || endpos64 + 288ll > int64_t(win_size) + 512ll) [[unlikely]] return false;
  const uint32_t inpos_init = LoadU32Be(cp + 11012);
  const uint32_t inend_va = LoadU32Be(cp + 11016);
  if (inpos_init > inend_va || (inend_va - inpos_init) > 0x04000000u) [[unlikely]] return false;
  if (!detail::Straight(window_va, win_size + 512u) ||
      !detail::Straight(inpos_init, (inend_va - inpos_init) + 16u)) [[unlikely]]
    return false;
  s.Hand(kWdHashLookup, uint32_t(amount));

  uint8_t* const win = ::banjo::hot::Raw(base, window_va);
  const uint8_t* const in_base = ::banjo::hot::Raw(base, inpos_init);
  const uint8_t* inpos = in_base;
  const uint8_t* const inend = in_base + (inend_va - inpos_init);
  const uint8_t* const main_tbl = cp + 24;
  const uint8_t* const len_tbl = cp + 2072;
  const uint8_t* const main_len = cp + 2584;
  const uint8_t* const len_len = cp + 3256;
  const uint8_t* const aligned_tbl = cp + 3508;
  const uint8_t* const aligned_len = cp + 3636;
  const uint8_t* const main_lr = cp + 3644;
  const uint8_t* const len_lr = cp + 9020;
  const uint8_t* const extra_bits = cp + 12004;
  const uint8_t* const pos_base = cp + 12056;

  uint32_t r0 = LoadU32Be(cp + 12);
  uint32_t r1 = LoadU32Be(cp + 16);
  uint32_t r2 = LoadU32Be(cp + 20);
  uint32_t bitbuf = LoadU32Be(cp + 11952);
  int32_t bitcount = int8_t(cp[11956]);

  const int32_t start_bufpos = bufpos;
  const int32_t endpos = int32_t(endpos64);

  auto emit_match = [&](uint32_t offset, uint32_t match_len) [[gnu::always_inline]] {
    const uint32_t match_src = (uint32_t(bufpos) - offset) & window_mask;
    const uint32_t dist = uint32_t(bufpos) - match_src;
    uint8_t* dst = win + uint32_t(bufpos);
    const uint8_t* src = win + match_src;
    if (dist < match_len && dist < 16u) {
      if (dist == 1u) {
        std::memset(dst, src[0], match_len);
      } else {
        for (uint32_t k = 0u; k < match_len; ++k)
          dst[k] = src[k];
      }
    } else {
      uint32_t rem = match_len;
#if defined(__aarch64__)
      while (rem >= 16u) {
        vst1q_u8(dst, vld1q_u8(src));
        dst += 16;
        src += 16;
        rem -= 16u;
      }
#else
      while (rem >= 16u) {
        std::memcpy(dst, src, 16);
        dst += 16;
        src += 16;
        rem -= 16u;
      }
#endif
      if (rem >= 8u) {
        uint64_t v;
        std::memcpy(&v, src, 8);
        std::memcpy(dst, &v, 8);
        dst += 8;
        src += 8;
        rem -= 8u;
      }
      if (rem >= 4u) {
        uint32_t v;
        std::memcpy(&v, src, 4);
        std::memcpy(dst, &v, 4);
        dst += 4;
        src += 4;
        rem -= 4u;
      }
      while (rem--)
        *dst++ = *src++;
    }
    bufpos += int32_t(match_len);
  };

  // Wave 47: 64-bit bitbuffer fast path while >= 8 input bytes remain (eliminates per-field refill & inend checks).
  int32_t valid64 = bitcount + 16;
  if (valid64 >= 0 && valid64 <= 32 && inpos + 8 <= inend) {
    uint64_t b64 = (valid64 == 0) ? 0ull : (uint64_t(bitbuf & (~0u << (32 - valid64))) << 32);
    auto refill32 = [&]() [[gnu::always_inline]] {
      uint32_t raw;
      std::memcpy(&raw, inpos, 4);
      inpos += 4;
      const uint64_t w32 = uint64_t((raw << 16) | (raw >> 16));
      b64 |= w32 << (32 - valid64);
      valid64 += 32;
    };
    while (bufpos < endpos && inpos + 8 <= inend) {
      if (valid64 < 32) refill32();
      uint32_t top = uint32_t(b64 >> 32);
      int32_t sym = LoadI16Be(main_tbl + ((top >> 21) & 0x7FEu));
      if (sym < 0) {
        uint32_t mask = 1u << 21;
        do {
          const uint32_t bit = (top & mask) != 0u ? 1u : 0u;
          mask >>= 1;
          sym = LoadI16Be(main_lr + (uint32_t(bit - uint32_t(sym << 1)) << 1));
        } while (sym < 0);
      }
      {
        const uint32_t nb = main_len[uint32_t(sym)];
        b64 = (nb >= 64u) ? 0ull : (b64 << nb);
        valid64 -= int32_t(nb);
      }
      if (sym < 256) {
        win[bufpos++] = uint8_t(sym);
        continue;
      }
      const int32_t code = sym - 256;
      uint32_t len_hdr = uint32_t(code) & 7u;
      if (len_hdr == 7u) {
        top = uint32_t(b64 >> 32);
        int32_t lsym = LoadI16Be(len_tbl + ((top >> 23) & 0x1FEu));
        if (lsym < 0) {
          uint32_t mask = 1u << 23;
          do {
            const uint32_t bit = (top & mask) != 0u ? 1u : 0u;
            mask >>= 1;
            lsym = LoadI16Be(len_lr + (uint32_t(bit - uint32_t(lsym << 1)) << 1));
          } while (lsym < 0);
        }
        const uint32_t nb = len_len[uint32_t(lsym)];
        b64 = (nb >= 64u) ? 0ull : (b64 << nb);
        valid64 -= int32_t(nb);
        len_hdr = uint32_t(lsym) + 7u;
      }
      const int32_t slot = int8_t(code >> 3);
      uint32_t offset;
      if (slot > 2) {
        if (valid64 < 32) refill32();
        if constexpr (kAligned) {
          const uint32_t eb = extra_bits[uint32_t(slot)];
          if (eb >= 3u) {
            uint32_t vbits = 0u;
            if (eb > 3u) {
              const uint32_t n = eb - 3u;
              const uint32_t rsh = 35u - eb;
              const uint32_t t0 = uint32_t(b64 >> 32);
              vbits = (rsh & 32u) ? 0u : (t0 >> (rsh & 31u));
              b64 <<= n;
              valid64 -= int32_t(n);
            }
            const int32_t asym = int8_t(aligned_tbl[uint32_t(b64 >> 32) >> 25]);
            const uint32_t alen = aligned_len[uint32_t(asym)];
            b64 <<= alen;
            valid64 -= int32_t(alen);
            offset = LoadU32Be(pos_base + uint32_t(slot) * 4u) + (vbits << 3) + uint32_t(asym);
          } else if (eb != 0u) {
            const uint32_t rsh = 32u - eb;
            const uint32_t vbits = uint32_t(b64 >> 32) >> rsh;
            b64 <<= eb;
            valid64 -= int32_t(eb);
            offset = LoadU32Be(pos_base + uint32_t(slot) * 4u) + vbits;
          } else {
            offset = LoadU32Be(pos_base + uint32_t(slot) * 4u);
          }
        } else {
          if (slot > 3) {
            const uint32_t eb = extra_bits[uint32_t(slot)];
            const uint32_t rsh = 32u - eb;
            const uint32_t vbits = (rsh & 32u) ? 0u : (uint32_t(b64 >> 32) >> (rsh & 31u));
            b64 <<= eb;
            valid64 -= int32_t(eb);
            offset = LoadU32Be(pos_base + uint32_t(slot) * 4u) + vbits;
          } else {
            offset = LoadU32Be(pos_base + 12u);
          }
        }
        r2 = r1;
        r1 = r0;
        r0 = offset;
      } else if (slot == 0) {
        offset = r0;
      } else if (slot == 1) {
        offset = r1;
        r1 = r0;
        r0 = offset;
      } else {
        offset = r2;
        r2 = r0;
        r0 = offset;
      }
      emit_match(offset, len_hdr + 2u);
    }
    while (valid64 > 32) {
      inpos -= 2;
      valid64 -= 16;
    }
    bitbuf = uint32_t(b64 >> 32);
    if (valid64 < 32) {
      bitbuf &= (valid64 <= 0) ? 0u : (~0u << (32 - valid64));
    }
    bitcount = valid64 - 16;
  }

  auto refill16 = [&]() [[gnu::always_inline]] {
    const uint32_t w = uint32_t(inpos[0]) | (uint32_t(inpos[1]) << 8);
    inpos += 2;
    const uint32_t sh = uint32_t(-bitcount);
    bitbuf |= (sh & 32u) ? 0u : (w << (sh & 31u));
    bitcount = int8_t(bitcount + 16);
  };

  while (bufpos < endpos) {
    int32_t sym = LoadI16Be(main_tbl + ((bitbuf >> 21) & 0x7FEu));
    if (sym < 0) {
      uint32_t mask = 1u << 21;
      do {
        const uint32_t bit = (bitbuf & mask) != 0u ? 1u : 0u;
        mask >>= 1;
        sym = LoadI16Be(main_lr + (uint32_t(bit - uint32_t(sym << 1)) << 1));
      } while (sym < 0);
    }
    if (inpos >= inend) [[unlikely]] {
      StoreU32Be(cp + 12, r0);
      StoreU32Be(cp + 16, r1);
      StoreU32Be(cp + 20, r2);
      if (bufpos > start_bufpos)
        ::banjo::hot::Card(base, window_va + uint32_t(start_bufpos), uint32_t(bufpos - start_bufpos));
      ::banjo::hot::Card(base, ctx_va + 12u, 12u);
      out_r3 = ~0ull;
      return true;
    }
    {
      const uint32_t nb = main_len[uint32_t(sym)];
      bitbuf = (nb & 32u) ? 0u : (bitbuf << (nb & 31u));
      bitcount = int8_t(bitcount - int32_t(nb));
      if (bitcount <= 0)
        refill16();
    }
    if (sym < 256) {
      win[bufpos++] = uint8_t(sym);
      continue;
    }
    const int32_t code = sym - 256;
    uint32_t len_hdr = uint32_t(code) & 7u;
    if (len_hdr == 7u) {
      int32_t lsym = LoadI16Be(len_tbl + ((bitbuf >> 23) & 0x1FEu));
      if (lsym < 0) {
        uint32_t mask = 1u << 23;
        do {
          const uint32_t bit = (bitbuf & mask) != 0u ? 1u : 0u;
          mask >>= 1;
          lsym = LoadI16Be(len_lr + (uint32_t(bit - uint32_t(lsym << 1)) << 1));
        } while (lsym < 0);
      }
      const uint32_t nb = len_len[uint32_t(lsym)];
      bitbuf = (nb & 32u) ? 0u : (bitbuf << (nb & 31u));
      bitcount = int8_t(bitcount - int32_t(nb));
      if (bitcount <= 0)
        refill16();
      len_hdr = uint32_t(lsym) + 7u;
    }
    const int32_t slot = int8_t(code >> 3);
    uint32_t offset;
    if (slot > 2) {
      if constexpr (kAligned) {
        const uint32_t eb = extra_bits[uint32_t(slot)];
        if (eb >= 3u) {
          uint32_t vbits = 0u;
          if (eb > 3u) {
            const uint32_t n = eb - 3u;
            const uint32_t rsh = 35u - eb;
            vbits = (rsh & 32u) ? 0u : (bitbuf >> (rsh & 31u));
            bitbuf = (n & 32u) ? 0u : (bitbuf << (n & 31u));
            bitcount = int8_t(bitcount - int32_t(n));
            if (bitcount <= 0)
              refill16();
          }
          const int32_t asym = int8_t(aligned_tbl[bitbuf >> 25]);
          const uint32_t alen = aligned_len[uint32_t(asym)];
          bitbuf = (alen & 32u) ? 0u : (bitbuf << (alen & 31u));
          bitcount = int8_t(bitcount - int32_t(alen));
          if (bitcount <= 0)
            refill16();
          offset = LoadU32Be(pos_base + uint32_t(slot) * 4u) + (vbits << 3) + uint32_t(asym);
        } else if (eb != 0u) {
          const uint32_t rsh = 32u - eb;
          const uint32_t vbits = (rsh & 32u) ? 0u : (bitbuf >> (rsh & 31u));
          bitbuf = (eb & 32u) ? 0u : (bitbuf << (eb & 31u));
          bitcount = int8_t(bitcount - int32_t(eb));
          if (bitcount <= 0)
            refill16();
          offset = LoadU32Be(pos_base + uint32_t(slot) * 4u) + vbits;
        } else {
          offset = LoadU32Be(pos_base + uint32_t(slot) * 4u);
        }
      } else {
        if (slot > 3) {
          const uint32_t eb = extra_bits[uint32_t(slot)];
          const uint32_t rsh = 32u - eb;
          const uint32_t vbits = (rsh & 32u) ? 0u : (bitbuf >> (rsh & 31u));
          bitbuf = (eb & 32u) ? 0u : (bitbuf << (eb & 31u));
          bitcount = int8_t(bitcount - int32_t(eb));
          if (bitcount <= 0) {
            refill16();
            if (bitcount <= 0)
              refill16();
          }
          offset = LoadU32Be(pos_base + uint32_t(slot) * 4u) + vbits;
        } else {
          offset = LoadU32Be(pos_base + 12u);
        }
      }
      r2 = r1;
      r1 = r0;
      r0 = offset;
    } else if (slot == 0) {
      offset = r0;
    } else if (slot == 1) {
      offset = r1;
      r1 = r0;
      r0 = offset;
    } else {
      offset = r2;
      r2 = r0;
      r0 = offset;
    }
    emit_match(offset, len_hdr + 2u);
  }

  StoreU32Be(cp + 12, r0);
  StoreU32Be(cp + 16, r1);
  StoreU32Be(cp + 20, r2);
  cp[11956] = uint8_t(bitcount);
  StoreU32Be(cp + 11952, bitbuf);
  StoreU32Be(cp + 11012, inpos_init + uint32_t(inpos - in_base));
  StoreU32Be(cp + 11960, uint32_t(bufpos) & window_mask);
  ::banjo::hot::Card(base, window_va + uint32_t(start_bufpos), uint32_t(bufpos - start_bufpos));
  ::banjo::hot::Card(base, ctx_va + 12u, 12u);
  ::banjo::hot::Card(base, ctx_va + 11012u, 4u);
  ::banjo::hot::Card(base, ctx_va + 11952u, 12u);
  out_r3 = uint64_t(uint32_t(bufpos - endpos));
  return true;
}

template <bool kAligned, class S, class PrefixFn, class MainFn>
[[gnu::always_inline]] inline bool RunTop(PPCContext& __restrict ctx, uint8_t* base, S& s,
                                          PrefixFn&& prefix_fn, MainFn&& main_fallback_fn) {
  const uint32_t ctx_va = ctx.r3.u32;
  int32_t bufpos = int32_t(ctx.r4.u32);
  const int32_t orig_bufpos = bufpos;
  const int32_t amount = int32_t(ctx.r5.u32);
  if (bufpos < 0 || !::banjo::hand::detail::Straight(ctx_va, 11964u)) [[unlikely]]
    return false;
  int32_t rem = amount;
  bool did_prefix = false;
  if (bufpos < 257) {
    const int32_t sub_amt = (257 - bufpos < amount) ? (257 - bufpos) : amount;
    const uint64_t orig_lr = ctx.lr;
    ctx.r3.u64 = ctx_va;
    ctx.r4.u64 = uint32_t(bufpos);
    ctx.r5.u64 = uint32_t(sub_amt);
    ctx.lr = kAligned ? 0x8398490Cu : 0x839840F4u;
    prefix_fn(ctx, base);
    ctx.lr = orig_lr;
    if (s.Stopped()) return true;
    const int32_t new_bufpos = int32_t(ctx.r3.u32);
    ::banjo::hand::wd_detail::Store32(base, ctx_va + 11960u, uint32_t(new_bufpos));
    ::banjo::hot::Card(base, ctx_va + 11960u, 4u);
    if (s.Stopped()) return true;
    rem = int32_t(uint32_t(bufpos) - uint32_t(new_bufpos) + uint32_t(amount));
    if (rem <= 0) {
      ctx.r3.u64 = uint64_t(int64_t(rem));
      return true;
    }
    bufpos = new_bufpos;
    did_prefix = true;
  }
  uint64_t out_r3 = 0;
  if (bufpos >= 0 && RunFast<kAligned>(base, ctx_va, bufpos, rem, s, out_r3)) {
    ctx.r3.u64 = out_r3;
    return true;
  }
  if (did_prefix) {
    const uint64_t orig_lr = ctx.lr;
    ctx.r3.u64 = ctx_va;
    ctx.r4.u64 = uint32_t(bufpos);
    ctx.r5.u64 = uint32_t(rem);
    ctx.lr = kAligned ? 0x83984938u : 0x83984120u;
    main_fallback_fn(ctx, base);
    ctx.lr = orig_lr;
    return true;
  }
  ctx.r3.u64 = ctx_va;
  ctx.r4.u64 = uint32_t(orig_bufpos);
  ctx.r5.u64 = uint32_t(amount);
  return false;
}
}  // namespace wd_lzx

namespace n_839844A0 {
template <class S>
[[gnu::always_inline]] inline bool Compute(uint8_t* base, uint32_t ctx_va, int32_t bufpos, int32_t amount, S& s,
                                           uint64_t& out_r3) {
  return wd_lzx::RunFast<true>(base, ctx_va, bufpos, amount, s, out_r3);
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(base, ctx.r3.u32, ctx.r4.s32, ctx.r5.s32, s, ctx.r3.u64);
}
}  // namespace n_838F91D0

namespace n_83983D38 {
template <class S>
[[gnu::always_inline]] inline bool Compute(uint8_t* base, uint32_t ctx_va, int32_t bufpos, int32_t amount, S& s,
                                           uint64_t& out_r3) {
  return wd_lzx::RunFast<false>(base, ctx_va, bufpos, amount, s, out_r3);
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(base, ctx.r3.u32, ctx.r4.s32, ctx.r5.s32, s, ctx.r3.u64);
}
}  // namespace n_838F8A68

// Wave 36: AABB vs N-Plane frustum/occluder hull test (sub_836C1520, pure leaf; bitwise identical to n_836C1520.h).
// Returns 0 = inside all planes, 1 = intersects >=1 plane, 2 = outside >=1 plane (early exit).
namespace n_837497A0 {
template <class S>
[[gnu::always_inline]] inline bool Compute(PPCContext& __restrict ctx, uint8_t* base, uint32_t min_va,
                                           uint32_t max_va, uint32_t planes_va, uint32_t count, S& s,
                                           uint64_t& out_r3) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  if (count == 0u) {
    s.Hand(kWdHashLookup, 0);
    out_r3 = 0ull;
    return true;
  }
  if (count > 4096u) [[unlikely]] return false;
  const uint32_t ma = min_va & ~15u;
  const uint32_t mb = max_va & ~15u;
  const uint32_t pa = planes_va & ~15u;
  if (!detail::Straight(ma, 16u) || !detail::Straight(mb, 16u) || !detail::Straight(pa, count * 16u)) [[unlikely]]
    return false;
  s.Hand(kWdHashLookup, count * 16u);
  ctx.fpscr.enableFlushMode();
#if defined(__aarch64__)
  auto load_vec = [](const uint8_t* p) -> float32x4_t {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
  };
  const float32x4_t vmin = load_vec(::banjo::hot::Raw(base, ma));
  const float32x4_t vmax = load_vec(::banjo::hot::Raw(base, mb));
  const float32x4_t vzero = vdupq_n_f32(0.0f);
  const uint8_t* pp = ::banjo::hot::Raw(base, pa);
  uint32_t res = 0u;
  uint32_t i = 0u;
  for (; i + 4u <= count; i += 4u, pp += 64) {
    const float32x4_t p0 = load_vec(pp + 0);
    const float32x4_t p1 = load_vec(pp + 16);
    const float32x4_t p2 = load_vec(pp + 32);
    const float32x4_t p3 = load_vec(pp + 48);
    const uint32x4_t m0 = vcgeq_f32(p0, vzero);
    const uint32x4_t m1 = vcgeq_f32(p1, vzero);
    const uint32x4_t m2 = vcgeq_f32(p2, vzero);
    const uint32x4_t m3 = vcgeq_f32(p3, vzero);
    const float32x4_t lo0 = vmulq_f32(p0, vmin), hi0 = vmulq_f32(p0, vmax);
    const float32x4_t lo1 = vmulq_f32(p1, vmin), hi1 = vmulq_f32(p1, vmax);
    const float32x4_t lo2 = vmulq_f32(p2, vmin), hi2 = vmulq_f32(p2, vmax);
    const float32x4_t lo3 = vmulq_f32(p3, vmin), hi3 = vmulq_f32(p3, vmax);
    const float32x4_t pos0 = vbslq_f32(m0, hi0, lo0), neg0 = vbslq_f32(m0, lo0, hi0);
    const float32x4_t pos1 = vbslq_f32(m1, hi1, lo1), neg1 = vbslq_f32(m1, lo1, hi1);
    const float32x4_t pos2 = vbslq_f32(m2, hi2, lo2), neg2 = vbslq_f32(m2, lo2, hi2);
    const float32x4_t pos3 = vbslq_f32(m3, hi3, lo3), neg3 = vbslq_f32(m3, lo3, hi3);
    const float32x4_t pdots = vpaddq_f32(vpaddq_f32(pos0, pos1), vpaddq_f32(pos2, pos3));
    if (vmaxvq_u32(vcltq_f32(pdots, vzero)) != 0u) {
      out_r3 = 2ull;
      return true;
    }
    const float32x4_t ndots = vpaddq_f32(vpaddq_f32(neg0, neg1), vpaddq_f32(neg2, neg3));
    if (vmaxvq_u32(vcltq_f32(ndots, vzero)) != 0u)
      res = 1u;
  }
  for (; i < count; ++i, pp += 16) {
    const float32x4_t p = load_vec(pp);
    const uint32x4_t m = vcgeq_f32(p, vzero);
    const float32x4_t lo = vmulq_f32(p, vmin), hi = vmulq_f32(p, vmax);
    const float32x4_t pos = vbslq_f32(m, hi, lo);
    const float32x4_t neg = vbslq_f32(m, lo, hi);
    const float32x4_t pair = vpaddq_f32(pos, neg);
    const float32x4_t dots = vpaddq_f32(pair, pair);
    if (vgetq_lane_f32(dots, 0) < 0.0f) {
      out_r3 = 2ull;
      return true;
    }
    if (vgetq_lane_f32(dots, 1) < 0.0f)
      res = 1u;
  }
  out_r3 = uint64_t(res);
  return true;
#else
  float vmin[4], vmax[4];
  const uint8_t* pmin = ::banjo::hot::Raw(base, ma);
  const uint8_t* pmax = ::banjo::hot::Raw(base, mb);
  for (int k = 0; k < 4; ++k) {
    vmin[k] = wd_detail::LoadF32(pmin + k * 4);
    vmax[k] = wd_detail::LoadF32(pmax + k * 4);
  }
  const uint8_t* pp = ::banjo::hot::Raw(base, pa);
  uint32_t res = 0u;
  for (uint32_t i = 0; i < count; ++i, pp += 16) {
    float pos[4], neg[4];
    for (int k = 0; k < 4; ++k) {
      const float pk = wd_detail::LoadF32(pp + k * 4);
      const bool ge = pk >= 0.0f;
      pos[k] = pk * (ge ? vmax[k] : vmin[k]);
      neg[k] = pk * (ge ? vmin[k] : vmax[k]);
    }
    const float pdot = (pos[3] + pos[2]) + (pos[1] + pos[0]);
    if (pdot < 0.0f) {
      out_r3 = 2ull;
      return true;
    }
    const float ndot = (neg[3] + neg[2]) + (neg[1] + neg[0]);
    if (ndot < 0.0f)
      res = 1u;
  }
  out_r3 = uint64_t(res);
  return true;
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, s, ctx.r3.u64);
}
}  // namespace n_836C1520

// Wave 36: AABB vs Frustum visibility test (sub_8241F768, pure leaf; bitwise identical to n_8241F768.h).
// Returns 1 = visible (not culled by any plane), 0 = culled (dot(n_vertex, plane) > 0 for at least one plane).
namespace n_8242F798 {
template <class S>
[[gnu::always_inline]] inline bool Compute(PPCContext& __restrict ctx, uint8_t* base, uint32_t frustum_va,
                                           uint32_t aabb_va, S& s, uint64_t& out_r3) {
  if (!On(kWdHashLookup)) [[unlikely]] return false;
  if (!detail::Straight(frustum_va, 288u)) [[unlikely]] return false;
  const uint32_t count = wd_detail::Load32(base, frustum_va + 284u) + 6u;
  if (count == 0u) {
    s.Hand(kWdHashLookup, 0);
    out_r3 = 1ull;
    return true;
  }
  if (count > 256u || !detail::Straight(aabb_va, 24u) || !detail::Straight(frustum_va, count * 16u) ||
      !detail::Straight(0x82000B54u, 4u)) [[unlikely]]
    return false;
  s.Hand(kWdHashLookup, count * 16u);
  ctx.fpscr.enableFlushMode();
  const float w_val = wd_detail::LoadF32(::banjo::hot::Raw(base, 0x82000B54u));
  const uint8_t* ap = ::banjo::hot::Raw(base, aabb_va);
#if defined(__aarch64__)
  auto load_vec = [](const uint8_t* p) -> float32x4_t {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
  };
  const float min_arr[4] = {wd_detail::LoadF32(ap + 0), wd_detail::LoadF32(ap + 4), wd_detail::LoadF32(ap + 8), w_val};
  const float max_arr[4] = {wd_detail::LoadF32(ap + 12), wd_detail::LoadF32(ap + 16), wd_detail::LoadF32(ap + 20), w_val};
  const float32x4_t vmin = vld1q_f32(min_arr);
  const float32x4_t vmax = vld1q_f32(max_arr);
  const float32x4_t vzero = vdupq_n_f32(0.0f);
  const uint8_t* pp = ::banjo::hot::Raw(base, frustum_va);
  uint32_t i = 0u;
  for (; i + 4u <= count; i += 4u, pp += 64) {
    const float32x4_t p0 = load_vec(pp + 0);
    const float32x4_t p1 = load_vec(pp + 16);
    const float32x4_t p2 = load_vec(pp + 32);
    const float32x4_t p3 = load_vec(pp + 48);
    const float32x4_t s0 = vbslq_f32(vcgeq_f32(p0, vzero), vmulq_f32(p0, vmin), vmulq_f32(p0, vmax));
    const float32x4_t s1 = vbslq_f32(vcgeq_f32(p1, vzero), vmulq_f32(p1, vmin), vmulq_f32(p1, vmax));
    const float32x4_t s2 = vbslq_f32(vcgeq_f32(p2, vzero), vmulq_f32(p2, vmin), vmulq_f32(p2, vmax));
    const float32x4_t s3 = vbslq_f32(vcgeq_f32(p3, vzero), vmulq_f32(p3, vmin), vmulq_f32(p3, vmax));
    const float32x4_t dots = vpaddq_f32(vpaddq_f32(s0, s1), vpaddq_f32(s2, s3));
    if (vmaxvq_u32(vcgtq_f32(dots, vzero)) != 0u) {
      out_r3 = 0ull;
      return true;
    }
  }
  for (; i < count; ++i, pp += 16) {
    const float32x4_t p = load_vec(pp);
    const float32x4_t sel = vbslq_f32(vcgeq_f32(p, vzero), vmulq_f32(p, vmin), vmulq_f32(p, vmax));
    const float32x4_t dp = vpaddq_f32(sel, sel);
    if (vgetq_lane_f32(vpaddq_f32(dp, dp), 0) > 0.0f) {
      out_r3 = 0ull;
      return true;
    }
  }
  out_r3 = 1ull;
  return true;
#else
  const float vmin[4] = {wd_detail::LoadF32(ap + 0), wd_detail::LoadF32(ap + 4), wd_detail::LoadF32(ap + 8), w_val};
  const float vmax[4] = {wd_detail::LoadF32(ap + 12), wd_detail::LoadF32(ap + 16), wd_detail::LoadF32(ap + 20), w_val};
  const uint8_t* pp = ::banjo::hot::Raw(base, frustum_va);
  for (uint32_t i = 0; i < count; ++i, pp += 16) {
    float s_lane[4];
    for (int k = 0; k < 4; ++k) {
      const float pk = wd_detail::LoadF32(pp + k * 4);
      s_lane[k] = pk * (pk >= 0.0f ? vmin[k] : vmax[k]);
    }
    const float dot = (s_lane[3] + s_lane[2]) + (s_lane[1] + s_lane[0]);
    if (dot > 0.0f) {
      out_r3 = 0ull;
      return true;
    }
  }
  out_r3 = 1ull;
  return true;
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Compute(ctx, base, ctx.r3.u32, ctx.r4.u32, s, ctx.r3.u64);
}
}  // namespace n_8241F768

// Wave 46: Multi-channel Direct Form I Biquad IIR audio filter (sub_8396EA28, 25% of XT@83939668).
namespace n_839F9728 {
template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext& __restrict ctx, uint8_t* base, uint32_t filt_va,
                                       uint32_t buf_va, S& s) {
  if (!On(kWdAudioMix)) [[unlikely]] return false;
  if (!detail::Straight(filt_va, 32u) || !detail::Straight(buf_va, 12u)) [[unlikely]] return false;
  const uint32_t x_hist_va = wd_detail::Load32(base, filt_va + 4u);
  const uint32_t y_hist_va = wd_detail::Load32(base, filt_va + 8u);
  const uint32_t a_va = wd_detail::Load32(base, filt_va + 12u);
  const uint32_t b_va = wd_detail::Load32(base, filt_va + 16u);
  const uint32_t num_ch = wd_detail::Load32(base, filt_va + 28u);
  const uint32_t samples_va = wd_detail::Load32(base, buf_va + 0u);
  const uint32_t total_samples = wd_detail::Load32(base, buf_va + 8u);
  if (num_ch == 0u || num_ch > 6u) [[unlikely]] return false;
  const uint32_t num_frames = total_samples / num_ch;
  if (num_frames == 0u) {
    ctx.fpscr.disableFlushMode();
    s.Hand(kWdAudioMix, 0u);
    return true;
  }
  if (num_frames > 65536u) [[unlikely]] return false;
  const uint32_t sample_bytes = num_frames * num_ch * 4u;
  if (!detail::Straight(x_hist_va, 48u) || !detail::Straight(y_hist_va, 48u) ||
      !detail::Straight(a_va, 12u) || !detail::Straight(b_va, 12u) ||
      !detail::Straight(samples_va, sample_bytes)) [[unlikely]] {
    return false;
  }
  if (wd_detail::Overlap(samples_va, sample_bytes, x_hist_va, 48u) ||
      wd_detail::Overlap(samples_va, sample_bytes, y_hist_va, 48u) ||
      wd_detail::Overlap(samples_va, sample_bytes, a_va, 12u) ||
      wd_detail::Overlap(samples_va, sample_bytes, b_va, 12u) ||
      wd_detail::Overlap(x_hist_va, 48u, y_hist_va, 48u)) [[unlikely]] {
    return false;
  }
  const uint8_t* ap = ::banjo::hot::Raw(base, a_va);
  const uint8_t* bp = ::banjo::hot::Raw(base, b_va);
  const float b0 = wd_detail::LoadF32(bp + 0u);
  const float b1 = wd_detail::LoadF32(bp + 4u);
  const float b2 = wd_detail::LoadF32(bp + 8u);
  const float a1 = wd_detail::LoadF32(ap + 4u);
  const float a2 = wd_detail::LoadF32(ap + 8u);
  if (!std::isfinite(b0) || !std::isfinite(b1) || !std::isfinite(b2) ||
      !std::isfinite(a1) || !std::isfinite(a2)) [[unlikely]] {
    return false;
  }
  uint8_t* xhp = ::banjo::hot::Raw(base, x_hist_va);
  uint8_t* yhp = ::banjo::hot::Raw(base, y_hist_va);
  float x1[6], x2[6], y1[6], y2[6];
  for (uint32_t k = 0u; k < num_ch; ++k) {
    const uint32_t off2 = 20u - k * 4u;
    const uint32_t off1 = 44u - k * 4u;
    x2[k] = wd_detail::LoadF32(xhp + off2);
    x1[k] = wd_detail::LoadF32(xhp + off1);
    y2[k] = wd_detail::LoadF32(yhp + off2);
    y1[k] = wd_detail::LoadF32(yhp + off1);
    if (!std::isfinite(x2[k]) || !std::isfinite(x1[k]) ||
        !std::isfinite(y2[k]) || !std::isfinite(y1[k])) [[unlikely]] {
      return false;
    }
  }
  s.Hand(kWdAudioMix, num_frames * num_ch);
  if (!s.Note(samples_va, sample_bytes) || !s.Note(x_hist_va, 48u) || !s.Note(y_hist_va, 48u)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, samples_va, sample_bytes);
  ::banjo::hot::Card(base, x_hist_va, 48u);
  ::banjo::hot::Card(base, y_hist_va, 48u);
  ctx.fpscr.disableFlushMode();

  float bias;
  const uint32_t bias_bits = 0x1E3CE508u;
  std::memcpy(&bias, &bias_bits, 4);
  uint8_t* sp = ::banjo::hot::Raw(base, samples_va);

#if defined(__aarch64__)
  if (num_ch == 6u) {
    const float32x4_t vb0 = vdupq_n_f32(b0), vb1 = vdupq_n_f32(b1), vb2 = vdupq_n_f32(b2);
    const float32x4_t va1 = vdupq_n_f32(a1), va2 = vdupq_n_f32(a2), vbias = vdupq_n_f32(bias);
    float32x4_t vx1 = vld1q_f32(x1), vx2 = vld1q_f32(x2);
    float32x4_t vy1 = vld1q_f32(y1), vy2 = vld1q_f32(y2);
    const float32x2_t vb0_2 = vdup_n_f32(b0), vb1_2 = vdup_n_f32(b1), vb2_2 = vdup_n_f32(b2);
    const float32x2_t va1_2 = vdup_n_f32(a1), va2_2 = vdup_n_f32(a2), vbias_2 = vdup_n_f32(bias);
    float32x2_t tx1 = vld1_f32(x1 + 4), tx2 = vld1_f32(x2 + 4);
    float32x2_t ty1 = vld1_f32(y1 + 4), ty2 = vld1_f32(y2 + 4);
    for (uint32_t f = 0u; f < num_frames; ++f, sp += 24u) {
      const float32x4_t sin4 = vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(sp)));
      const float32x4_t sx0 = vaddq_f32(sin4, vbias);
      const float32x4_t st0 = vmulq_f32(vy2, va2);
      const float32x4_t st1 = vfmaq_f32(vnegq_f32(st0), vx2, vb2);
      const float32x4_t st2 = vfmaq_f32(st1, vx1, vb1);
      const float32x4_t st3 = vnegq_f32(vfmaq_f32(vnegq_f32(st2), vy1, va1));
      const float32x4_t sy0 = vfmaq_f32(st3, sx0, vb0);
      vst1q_u8(sp, vrev32q_u8(vreinterpretq_u8_f32(sy0)));
      vx2 = vx1; vx1 = sx0; vy2 = vy1; vy1 = sy0;

      const float32x2_t sin2 = vreinterpret_f32_u8(vrev32_u8(vld1_u8(sp + 16u)));
      const float32x2_t dx0 = vadd_f32(sin2, vbias_2);
      const float32x2_t dt0 = vmul_f32(ty2, va2_2);
      const float32x2_t dt1 = vfma_f32(vneg_f32(dt0), tx2, vb2_2);
      const float32x2_t dt2 = vfma_f32(dt1, tx1, vb1_2);
      const float32x2_t dt3 = vneg_f32(vfma_f32(vneg_f32(dt2), ty1, va1_2));
      const float32x2_t dy0 = vfma_f32(dt3, dx0, vb0_2);
      vst1_u8(sp + 16u, vrev32_u8(vreinterpret_u8_f32(dy0)));
      tx2 = tx1; tx1 = dx0; ty2 = ty1; ty1 = dy0;
    }
    vst1q_f32(x1, vx1); vst1q_f32(x2, vx2); vst1q_f32(y1, vy1); vst1q_f32(y2, vy2);
    vst1_f32(x1 + 4, tx1); vst1_f32(x2 + 4, tx2); vst1_f32(y1 + 4, ty1); vst1_f32(y2 + 4, ty2);
  } else if (num_ch == 2u) {
    const float32x2_t vb0_2 = vdup_n_f32(b0), vb1_2 = vdup_n_f32(b1), vb2_2 = vdup_n_f32(b2);
    const float32x2_t va1_2 = vdup_n_f32(a1), va2_2 = vdup_n_f32(a2), vbias_2 = vdup_n_f32(bias);
    float32x2_t tx1 = vld1_f32(x1), tx2 = vld1_f32(x2);
    float32x2_t ty1 = vld1_f32(y1), ty2 = vld1_f32(y2);
    for (uint32_t f = 0u; f < num_frames; ++f, sp += 8u) {
      const float32x2_t sin2 = vreinterpret_f32_u8(vrev32_u8(vld1_u8(sp)));
      const float32x2_t dx0 = vadd_f32(sin2, vbias_2);
      const float32x2_t dt0 = vmul_f32(ty2, va2_2);
      const float32x2_t dt1 = vfma_f32(vneg_f32(dt0), tx2, vb2_2);
      const float32x2_t dt2 = vfma_f32(dt1, tx1, vb1_2);
      const float32x2_t dt3 = vneg_f32(vfma_f32(vneg_f32(dt2), ty1, va1_2));
      const float32x2_t dy0 = vfma_f32(dt3, dx0, vb0_2);
      vst1_u8(sp, vrev32_u8(vreinterpret_u8_f32(dy0)));
      tx2 = tx1; tx1 = dx0; ty2 = ty1; ty1 = dy0;
    }
    vst1_f32(x1, tx1); vst1_f32(x2, tx2); vst1_f32(y1, ty1); vst1_f32(y2, ty2);
  } else
#endif
  {
    const uint32_t stride = num_ch * 4u;
    for (uint32_t f = 0u; f < num_frames; ++f, sp += stride) {
      for (uint32_t k = 0u; k < num_ch; ++k) {
        const float x0 = wd_detail::LoadF32(sp + k * 4u) + bias;
        const float t0 = y2[k] * a2;
        const float t1 = std::fmaf(x2[k], b2, -t0);
        const float t2 = std::fmaf(x1[k], b1, t1);
        const float t3 = -std::fmaf(y1[k], a1, -t2);
        const float y0 = std::fmaf(x0, b0, t3);
        wd_detail::StoreF32(sp + k * 4u, y0);
        x2[k] = x1[k]; x1[k] = x0; y2[k] = y1[k]; y1[k] = y0;
      }
    }
  }
  for (uint32_t k = 0u; k < num_ch; ++k) {
    wd_detail::StoreF32(xhp + 20u - k * 4u, x2[k]);
    wd_detail::StoreF32(xhp + 44u - k * 4u, x1[k]);
    wd_detail::StoreF32(yhp + 20u - k * 4u, y2[k]);
    wd_detail::StoreF32(yhp + 44u - k * 4u, y1[k]);
  }
  return true;
}

template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  return Run(ctx, base, ctx.r3.u32, ctx.r4.u32, s);
}
}  // namespace n_8396EA28

// Wave 47: Disrupt job-system dequeue fast-empty path (59.3M calls, 381M arcs).
// Returns immediately with zero stack frame/spills when both queues are empty; falls through otherwise.
namespace n_82423F18 {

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
  const uint32_t mgr = ctx.r3.u32;
  if (!detail::Straight(mgr, 34944u)) [[unlikely]] return false;
  const uint32_t cap = wd_detail::Load32(base, mgr + 2116u);
  const uint32_t q0 = (cap == 2048u) ? (mgr + 2128u) : (mgr + 16u);
  const uint32_t q1 = q0 + ((cap == 2048u) ? 16400u : 1040u);
  if (((q0 | q1) & 7u) != 0u) [[unlikely]] return false;
  const uint64_t ht0 = __atomic_load_n(reinterpret_cast<const uint64_t*>(::banjo::hot::Raw(base, q0)), __ATOMIC_ACQUIRE);
  if (uint32_t(ht0) != uint32_t(ht0 >> 32)) return false;
  const uint64_t ht1 = __atomic_load_n(reinterpret_cast<const uint64_t*>(::banjo::hot::Raw(base, q1)), __ATOMIC_ACQUIRE);
  if (uint32_t(ht1) != uint32_t(ht1 >> 32)) return false;
  s.Hand(kWdLockFreePool, 0u);
  ctx.r3.u64 = 0u;
  return true;
}

}  // namespace n_82423F18

// Wave 47: {2i+1, 2i+1} BE u32 pair array initializer (147M arcs, drops dcbt + doubles NEON width).
namespace n_8252AA88 {

template <class C, class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  if (!On(kWdMemsetFill)) [[unlikely]] return false;
  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t obj = ctx.r3.u32;
  const uint32_t count = ctx.r4.u32;
  const uint32_t opt_buf = ctx.r5.u32;
  const uint32_t frame = r1_orig - 112u;
  if (!detail::Straight(frame, 112u) || !detail::Straight(obj, 20u) || count > 0x0FFFFFFFu) [[unlikely]] {
    return false;
  }
  if (count != 0u && opt_buf != 0u && !detail::Straight(opt_buf, count * 8u)) [[unlikely]] {
    return false;
  }
  s.Hand(kWdMemsetFill, count);

  const uint64_t saved_lr = ctx.lr;
  const uint64_t saved_r30 = ctx.r30.u64;
  const uint64_t saved_r31 = ctx.r31.u64;
  auto restore = [&]() [[gnu::always_inline]] {
    ctx.r1.u32 = r1_orig;
    ctx.r30.u64 = saved_r30;
    ctx.r31.u64 = saved_r31;
    ctx.lr = saved_lr;
  };

  if (!s.Note(r1_orig - 24u, 20u)) [[unlikely]] return true;
  wd_detail::Store64(base, r1_orig - 24u, saved_r30);
  wd_detail::Store64(base, r1_orig - 16u, saved_r31);
  wd_detail::Store32(base, r1_orig - 8u, uint32_t(saved_lr));
  if (!s.Note(frame, 4u)) [[unlikely]] return true;
  wd_detail::Store32(base, frame, r1_orig);

  if (!s.Note(obj, 20u)) [[unlikely]] return true;
  wd_detail::Store32(base, obj + 0u, 0u);
  wd_detail::Store32(base, obj + 4u, 0u);
  wd_detail::Store32(base, obj + 12u, count);
  uint32_t buf = 0u;
  if (count == 0u) {
    wd_detail::Store32(base, obj + 8u, 0u);
    *::banjo::hot::Raw(base, obj + 16u) = 1u;
    ::banjo::hot::Card(base, obj, 20u);
    ctx.r3.u64 = obj;
    restore();
    return true;
  }
  if (opt_buf != 0u) {
    buf = opt_buf;
    *::banjo::hot::Raw(base, obj + 16u) = 0u;
  } else {
    *::banjo::hot::Raw(base, obj + 16u) = 1u;
    ::banjo::hot::Card(base, obj, 20u);
    ctx.r1.u32 = frame;
    ctx.r3.u64 = uint32_t(count << 3);
    ctx.r30.u64 = count;
    ctx.r31.u64 = obj;
    ctx.lr = 0x8252AAE0u;
    C::sub_8254C320(ctx, base, s);
    if (s.Stopped()) {
      restore();
      return true;
    }
    buf = ctx.r3.u32;
  }
  if (!s.Note(obj + 8u, 4u)) [[unlikely]] {
    restore();
    return true;
  }
  wd_detail::Store32(base, obj + 8u, buf);
  ::banjo::hot::Card(base, obj, 20u);

  const uint32_t bytes = count * 8u;
  if (detail::Straight(buf, bytes)) {
    if (!s.Note(buf, bytes)) [[unlikely]] {
      restore();
      return true;
    }
    ::banjo::hot::Card(base, buf, bytes);
    uint8_t* dp = ::banjo::hot::Raw(base, buf);
    uint32_t i = 0u;
#if defined(__aarch64__)
    const uint32_t init_lanes[4] = {1u, 1u, 3u, 3u};
    uint32x4_t v = vld1q_u32(init_lanes);
    const uint32x4_t step = vdupq_n_u32(4u);
    for (; i + 2u <= count; i += 2u, dp += 16u) {
      vst1q_u8(dp, vrev32q_u8(vreinterpretq_u8_u32(v)));
      v = vaddq_u32(v, step);
    }
#endif
    for (; i < count; ++i, dp += 8u) {
      const uint32_t val = __builtin_bswap32(i * 2u + 1u);
      std::memcpy(dp, &val, 4);
      std::memcpy(dp + 4u, &val, 4);
    }
  } else {
    for (uint32_t i = 0u; i < count; ++i) {
      const uint32_t ea = buf + i * 8u;
      if (!s.Note(ea, 8u)) break;
      wd_detail::Store32(base, ea, i * 2u + 1u);
      wd_detail::Store32(base, ea + 4u, i * 2u + 1u);
      ::banjo::hot::Card(base, ea, 8u);
    }
  }
  ctx.r3.u64 = obj;
  restore();
  return true;
}

}  // namespace n_8252AA88

// Wave 47: Lock-free linear bump/slab allocator fast-path (19.0M calls, 115M arcs).
// Succeeds without 10-GPR frame spill when current slab has enough room; returns false on slow slab refill.
namespace n_82431968 {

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
  const uint32_t alloc = ctx.r3.u32;
  const uint32_t size = ctx.r4.u32;
  const uint32_t align = ctx.r5.u32;
  if (align == 0u || (align & (align - 1u)) != 0u || ((alloc + 16u) & 7u) != 0u ||
      !detail::Straight(alloc + 16u, 8u)) [[unlikely]] {
    return false;
  }
  s.Hand(kWdLockFreePool, 0u);
  auto* const head_p = reinterpret_cast<uint64_t*>(::banjo::hot::Raw(base, alloc + 16u));
  for (int tries = 0; tries < 8; ++tries) {
    uint64_t cur_be = __atomic_load_n(head_p, __ATOMIC_ACQUIRE);
    const uint64_t cur64 = __builtin_bswap64(cur_be);
    const uint32_t cur = uint32_t(cur64 >> 32);
    const uint32_t end = uint32_t(cur64);
    const uint64_t aligned64 = (uint64_t(cur) + uint64_t(align) - 1ull) & ~uint64_t(align - 1u);
    const uint64_t next64 = aligned64 + uint64_t(size);
    if (next64 > uint64_t(end)) return false;
    const uint64_t next_be = __builtin_bswap64((next64 << 32) | uint64_t(end));
    if (__atomic_compare_exchange_n(head_p, &cur_be, next_be, true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
      ::banjo::hot::Card(base, alloc + 16u, 8u);
      ctx.r3.u64 = uint32_t(aligned64);
      return true;
    }
  }
  return false;
}

}  // namespace n_82431968
