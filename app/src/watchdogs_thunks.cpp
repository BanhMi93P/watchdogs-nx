#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>

#include <cstring>

REX_EXTERN(__imp__sub_83B1C740);
REX_EXTERN(__imp__sub_8379C1A0);
REX_EXTERN(__imp__sub_838D08A8);
REX_EXTERN(__imp__sub_82E69C7C);
#if defined(__SWITCH__)
extern "C" unsigned char rex_card_groups[];
#endif

namespace watchdogs {

namespace {

inline uint32_t ReadBE32(const uint8_t* base, uint32_t addr) {
  uint32_t be = 0;
  std::memcpy(&be, base + addr, 4);
  return __builtin_bswap32(be);
}

inline void WriteBE32(uint8_t* base, uint32_t addr, uint32_t val) {
  const uint32_t be = __builtin_bswap32(val);
  std::memcpy(base + addr, &be, 4);
}

inline void MarkCardByte(uint8_t* base, uint32_t addr) {
  if (static_cast<int32_t>(addr) < 0) {
    base[addr >> 12] = 0u;
#if defined(__SWITCH__)
    __asm__ volatile("dmb ishst" ::: "memory");
    rex_card_groups[addr >> 18] = 0u;
#endif
  }
}

rex::runtime::FunctionDispatcher* g_fd = nullptr;

// ReXGlue miscompiles these four `bctr` tail-call dispatchers (`ERROR - detected jump to null value`)
// because r4 loads `*(0x840BCCDC + *(r9+48) * 48)` dynamically (TU4 kTableBase = 0x840BCCD8).
void wd_dispatch_840BCCD8_slot4(PPCContext& ctx, uint8_t* base, uint32_t r11) {
  const uint32_t r9 = ReadBE32(base, r11 + 24u);
  WriteBE32(base, r11 + 28u, 0u);
  ctx.r3.u64 = ReadBE32(base, r11 + 20u);
  const uint32_t idx = ReadBE32(base, r9 + 48u);
  const uint32_t offset = static_cast<uint32_t>((idx + (idx << 1)) << 4);
  constexpr uint32_t kTableBase = 0x840BCCD8u;
  constexpr uint32_t kSlot4Ptr = kTableBase + 4u;
  const uint32_t target = ReadBE32(base, offset + kSlot4Ptr);
  ctx.r4.u64 = target;
  ctx.r5.u64 = offset;
  ctx.r6.u64 = r9;
  ctx.r8.s64 = static_cast<int32_t>(0x840C0000u);
  ctx.r9.u64 = kSlot4Ptr;
  ctx.r10.u64 = static_cast<uint32_t>(idx << 1);
  ctx.r11.u64 = idx;
  if (target == 0) {
    static uint32_t logged = 0;
    if (logged++ < 8) {
      REXLOG_WARN("[watchdogs] wd_dispatch_840BCCD8_slot4 skipped zero/null dispatch (idx={}, target={:#010x})", idx, target);
    }
    return;
  }
  constexpr uint64_t kDispatchTableOff = 0x82000000ull + 0x2280000ull;  // REX_IMAGE_BASE + REX_IMAGE_SIZE (TU4)
  constexpr uint32_t kCodeBase = 0x82420000u;                           // REX_CODE_BASE (TU4)
  constexpr uint32_t kCodeSpan = 0x1C26AF4u + 0x10000u;                 // REX_CODE_SIZE + REX_THUNK_RESERVE_SIZE
  ::PPCFunc* fn = nullptr;
  if (uint32_t(target - kCodeBase) < kCodeSpan) [[likely]] {
    fn = *reinterpret_cast<::PPCFunc* const*>(base + kDispatchTableOff + (uint64_t(target - kCodeBase) * 2ull));
  }
  if (!fn && g_fd) [[unlikely]] {
    fn = g_fd->GetFunction(target);
  }
  if (!fn) {
    static uint32_t logged_miss = 0;
    if (logged_miss++ < 8) {
      REXLOG_WARN("[watchdogs] wd_dispatch_840BCCD8_slot4 unresolved target {:#010x} (idx={})", target, idx);
    }
    return;
  }
  fn(ctx, base);
}

void wd_fix_83A4A968(PPCContext& ctx, uint8_t* base) {
  const uint32_t r11 = ReadBE32(base, ctx.r3.u32 + 424u);
  ctx.r11.u64 = r11;
  ctx.r10.s64 = 0;
  WriteBE32(base, ctx.r3.u32 + 232u, 0u);
  if (r11 == 0) {
    return;
  }
  const uint32_t v0 = ReadBE32(base, r11 + 0u);
  ctx.r9.u64 = v0;
  if (v0 != 0) {
    return;
  }
  const uint32_t v4 = ReadBE32(base, r11 + 4u);
  ctx.r9.u64 = v4;
  if (v4 == 0) {
    return;
  }
  wd_dispatch_840BCCD8_slot4(ctx, base, r11);
}

void wd_fix_83A454F0(PPCContext& ctx, uint8_t* base) {
  const uint32_t r11 = ReadBE32(base, ctx.r3.u32 + 20u);
  ctx.r11.u64 = r11;
  if (r11 == 0) {
    return;
  }
  const uint32_t v0 = ReadBE32(base, r11 + 0u);
  ctx.r10.u64 = v0;
  if (v0 != 0) {
    return;
  }
  const uint32_t v4 = ReadBE32(base, r11 + 4u);
  ctx.r10.u64 = v4;
  if (v4 == 0) {
    return;
  }
  ctx.r10.s64 = 0;
  wd_dispatch_840BCCD8_slot4(ctx, base, r11);
}

void wd_fix_83A45778(PPCContext& ctx, uint8_t* base) {
  const uint32_t r11 = ReadBE32(base, ctx.r3.u32 + 12u);
  ctx.r11.u64 = r11;
  if (r11 == 0) {
    return;
  }
  const uint32_t v0 = ReadBE32(base, r11 + 0u);
  ctx.r10.u64 = v0;
  if (v0 != 0) {
    return;
  }
  const uint32_t v4 = ReadBE32(base, r11 + 4u);
  ctx.r10.u64 = v4;
  if (v4 == 0) {
    return;
  }
  ctx.r10.s64 = 0;
  wd_dispatch_840BCCD8_slot4(ctx, base, r11);
}

void wd_fix_83A45180(PPCContext& ctx, uint8_t* base) {
  const uint32_t guard = ReadBE32(base, ctx.r3.u32 + 12u);
  ctx.r11.u64 = guard;
  if (guard != 0) {
    return;
  }
  const uint32_t r11 = ReadBE32(base, ctx.r3.u32 + 0u);
  ctx.r11.u64 = r11;
  if (r11 == 0) {
    return;
  }
  const uint32_t v0 = ReadBE32(base, r11 + 0u);
  ctx.r10.u64 = v0;
  if (v0 != 0) {
    return;
  }
  const uint32_t v4 = ReadBE32(base, r11 + 4u);
  ctx.r10.u64 = v4;
  if (v4 == 0) {
    return;
  }
  ctx.r10.s64 = 0;
  wd_dispatch_840BCCD8_slot4(ctx, base, r11);
}

// 0x83B1D350 (TU4): li r8, 0; li r7, 0; b 0x83B1C740 (unclaimed gap thunk).
void wd_thunk_83B1D350(PPCContext& ctx, uint8_t* base) {
  ctx.r8.s64 = 0;
  ctx.r7.s64 = 0;
  __imp__sub_83B1C740(ctx, base);
}

// 0x8379C1A0 (TU4 external-sync catch-up): TU4 struct shrank by 20 bytes vs TU1
// (enabled byte: +116 -> +96, cur: +104 -> +84, tgt: +108 -> +88).
void wd_wrap_8379C1A0(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj = ctx.r3.u32;
  if (obj != 0 && base[obj + 96] != 0) {
    uint32_t be_cur = 0;
    uint32_t be_tgt = 0;
    std::memcpy(&be_cur, base + obj + 84, 4);
    std::memcpy(&be_tgt, base + obj + 88, 4);
    const uint32_t cur = __builtin_bswap32(be_cur);
    const uint32_t tgt = __builtin_bswap32(be_tgt);
    if (tgt > cur && (tgt - cur) > 2u) {
      const uint32_t clamped = cur + 2u;
      const uint32_t be_clamped = __builtin_bswap32(clamped);
      std::memcpy(base + obj + 88, &be_clamped, 4);
      static uint32_t logged = 0;
      if (logged++ < 8) {
        REXLOG_INFO("[watchdogs] sub_8379C1A0 external-sync catch-up clamped: cur={} tgt={} -> {}", cur, tgt, clamped);
      }
      __imp__sub_8379C1A0(ctx, base);
      uint32_t be_after = 0;
      std::memcpy(&be_after, base + obj + 88, 4);
      if (__builtin_bswap32(be_after) == clamped) {
        std::memcpy(base + obj + 88, &be_tgt, 4);
      }
      return;
    }
  }
  __imp__sub_8379C1A0(ctx, base);
}

// 0x824BEB60 / 0x824BEB68 / 0x824BEB70 (TU4): shared serializer tails inside sub_824BEB58 (vtable 0x8230F4B8).
void wd_stream_rw_n(PPCContext& ctx, uint8_t* base, uint32_t size) {
  const uint32_t obj = ctx.r3.u32;
  const uint32_t buf = ctx.r4.u32;
  const uint32_t mode = ReadBE32(base, obj + 4u);
  const uint8_t same_endian = base[obj + 32u];
  const uint32_t pos = ReadBE32(base, obj + 24u);
  if (mode == 0u) {
    for (uint32_t i = 0; i < size; ++i) {
      const uint32_t idx = (same_endian != 0u) ? i : (size - 1u - i);
      base[buf + i] = base[pos + idx];
      MarkCardByte(base, buf + i);
    }
  } else {
    for (uint32_t i = 0; i < size; ++i) {
      const uint32_t idx = (same_endian != 0u) ? i : (size - 1u - i);
      base[pos + i] = base[buf + idx];
      MarkCardByte(base, pos + i);
    }
  }
  const uint32_t next_pos = pos + size;
  WriteBE32(base, obj + 24u, next_pos);
  MarkCardByte(base, obj + 24u);
  ctx.r5.s64 = static_cast<int32_t>(size);
  ctx.r11.u64 = next_pos;
}

void wd_thunk_824BEB60(PPCContext& ctx, uint8_t* base) { wd_stream_rw_n(ctx, base, 2u); }
void wd_thunk_824BEB68(PPCContext& ctx, uint8_t* base) { wd_stream_rw_n(ctx, base, 4u); }
void wd_thunk_824BEB70(PPCContext& ctx, uint8_t* base) { wd_stream_rw_n(ctx, base, 8u); }

// 0x8391E3A8 (TU4): addi r3, r3, 320; b 0x838D08A8 (adjustor thunk in vtable 0x8223C338+232).
void wd_thunk_8391E3A8(PPCContext& ctx, uint8_t* base) {
  ctx.r3.s64 = ctx.r3.s64 + 320;
  __imp__sub_838D08A8(ctx, base);
}

// 0x82E69C30 (TU4): 25-insn vtable method tail-calling sub_82E69C7C (vtable 0x82102B78+24).
void wd_thunk_82E69C30(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj = ctx.r3.u32;
  const uint32_t p0 = ReadBE32(base, obj + 4u);
  const uint32_t p1 = ReadBE32(base, p0 + 0xD8u);
  ctx.r11.u64 = p1;
  if (p1 == 0u) {
    ctx.r3.s64 = 0;
    return;
  }
  uint8_t flag = base[obj + 16u];
  if (flag != 0u && base[p1 + 0x1ACu] == 0u) {
    base[obj + 16u] = 0u;
    MarkCardByte(base, obj + 16u);
    flag = 0u;
  }
  if (flag == 0u && base[p1 + 0x1ACu] != 0u) {
    ctx.r3.s64 = 0;
    return;
  }
  __imp__sub_82E69C7C(ctx, base);
}

}  // namespace

void RegisterExtraThunks(rex::runtime::FunctionDispatcher* fd) {
  if (!fd) {
    return;
  }
  g_fd = fd;
  struct ThunkEntry {
    uint32_t addr;
    ::PPCFunc* fn;
  };
  static constexpr ThunkEntry kThunks[] = {
      {0x83A4A968u, &wd_fix_83A4A968},
      {0x83A454F0u, &wd_fix_83A454F0},
      {0x83A45778u, &wd_fix_83A45778},
      {0x83A45180u, &wd_fix_83A45180},
      {0x83B1D350u, &wd_thunk_83B1D350},
      {0x8379C1A0u, &wd_wrap_8379C1A0},
      {0x824BEB60u, &wd_thunk_824BEB60},
      {0x824BEB68u, &wd_thunk_824BEB68},
      {0x824BEB70u, &wd_thunk_824BEB70},
      {0x8391E3A8u, &wd_thunk_8391E3A8},
      {0x82E69C30u, &wd_thunk_82E69C30},
  };
  int count = 0;
  for (const auto& entry : kThunks) {
    if (fd->SetFunction(entry.addr, entry.fn)) {
      ++count;
    } else {
      REXLOG_WARN("[watchdogs] Failed to register extra guest thunk at {:#010x}", entry.addr);
    }
  }
  REXLOG_INFO("[watchdogs] Registered {} extra guest thunks", count);
}

}  // namespace watchdogs
