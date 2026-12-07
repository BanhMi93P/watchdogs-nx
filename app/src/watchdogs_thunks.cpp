#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>

#include <cstring>

REX_EXTERN(__imp__sub_831B0008);
REX_EXTERN(__imp__sub_83204F70);
REX_EXTERN(__imp__sub_833A4428);
REX_EXTERN(__imp__sub_8377B708);
REX_EXTERN(__imp__sub_83A92088);
REX_EXTERN(__imp__sub_83EB23D0);
REX_EXTERN(__imp__sub_83715F88);

namespace watchdogs {

namespace {

// 0x826E19A8 (96 B leaf): copies 10 x 32-bit fields from r4+0x04..0x28 into r3+0x64..0x88,
// sets r10 = 0x820174B0, stores big-endian 0x820174B0 to *(uint32_t*)(r4), and returns.
void wd_thunk_826E19A8(PPCContext& ctx, uint8_t* base) {
  const uint32_t dst_va = ctx.r3.u32 + 0x64u;
  const uint32_t src_va = ctx.r4.u32 + 0x04u;
  std::memcpy(base + dst_va, base + src_va, 40);

  uint32_t be_r11 = 0;
  std::memcpy(&be_r11, base + (ctx.r4.u32 + 0x1Cu), 4);
  const uint32_t r11 = ((be_r11 & 0xFFu) << 24) | ((be_r11 & 0xFF00u) << 8) |
                       ((be_r11 >> 8) & 0xFF00u) | ((be_r11 >> 24) & 0xFFu);
  ctx.r11.u64 = r11;

  constexpr uint32_t kVtable = 0x820174B0u;
  ctx.r10.s64 = static_cast<int32_t>(kVtable);
  constexpr uint32_t kBeVtable = ((kVtable & 0xFFu) << 24) | ((kVtable & 0xFF00u) << 8) |
                                 ((kVtable >> 8) & 0xFF00u) | ((kVtable >> 24) & 0xFFu);
  std::memcpy(base + ctx.r4.u32, &kBeVtable, 4);
}

// 0x831B12A8: addi r3, r3, 4; b 0x831B0008 (vtable ptr at 0x8215B268)
void wd_thunk_831B12A8(PPCContext& ctx, uint8_t* base) {
  ctx.r3.s64 = ctx.r3.s64 + 4;
  __imp__sub_831B0008(ctx, base);
}

// 0x8321F160: lis r11, 0x8322; addi r4, r11, -9040 (0x8321DCB0); b 0x83204F70 (ptr at 0x821642E4)
void wd_thunk_8321F160(PPCContext& ctx, uint8_t* base) {
  ctx.r11.s64 = static_cast<int32_t>(0x83220000u);
  ctx.r4.s64 = ctx.r11.s64 + -9040;
  __imp__sub_83204F70(ctx, base);
}

// 0x833ABFA0: lis r11, 0x833A; addi r4, r11, -9880 (0x8339D968); b 0x833A4428
void wd_thunk_833ABFA0(PPCContext& ctx, uint8_t* base) {
  ctx.r11.s64 = static_cast<int32_t>(0x833A0000u);
  ctx.r4.s64 = ctx.r11.s64 + -9880;
  __imp__sub_833A4428(ctx, base);
}

// 0x8377B6F8: cmpwi cr6, r4, 0; bne cr6, 0x8377B708; li r3, 0; blr (ptr at 0x82210564)
void wd_thunk_8377B6F8(PPCContext& ctx, uint8_t* base) {
  if (ctx.r4.s32 != 0) {
    __imp__sub_8377B708(ctx, base);
    return;
  }
  ctx.r3.s64 = 0;
}

// 0x83A92C98: li r8, 0; li r7, 0; b 0x83A92088
void wd_thunk_83A92C98(PPCContext& ctx, uint8_t* base) {
  ctx.r8.s64 = 0;
  ctx.r7.s64 = 0;
  __imp__sub_83A92088(ctx, base);
}

// 0x83EB2430: mr r3, r4; b 0x83EB23D0 (ptrs at 0x822E22A0, 0x822E2418)
void wd_thunk_83EB2430(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = ctx.r4.u64;
  __imp__sub_83EB23D0(ctx, base);
}

// 4-byte `blr` (0x4E800020) stubs inside unclaimed true gaps
void wd_thunk_blr(PPCContext& /*ctx*/, uint8_t* /*base*/) {}

// 0x83715F88 wrapper and empty-switch bctr dispatcher use BE32 memory helpers.
inline uint32_t ReadBE32(const uint8_t* base, uint32_t addr) {
  uint32_t be = 0;
  std::memcpy(&be, base + addr, 4);
  return __builtin_bswap32(be);
}

inline void WriteBE32(uint8_t* base, uint32_t addr, uint32_t val) {
  const uint32_t be = __builtin_bswap32(val);
  std::memcpy(base + addr, &be, 4);
}

rex::runtime::FunctionDispatcher* g_fd = nullptr;

// ReXGlue miscompiled these four `bctr` tail-call dispatchers into empty `switch (ctx.r7.u32)` traps
// (`ERROR - detected jump to null value`) because r4 loads `*(0x84029ABC + *(r9+48) * 48)` dynamically.
void wd_dispatch_84029AB8_slot4(PPCContext& ctx, uint8_t* base, uint32_t r11) {
  const uint32_t r9 = ReadBE32(base, r11 + 24u);
  WriteBE32(base, r11 + 28u, 0u);
  ctx.r3.u64 = ReadBE32(base, r11 + 20u);
  const uint32_t idx = ReadBE32(base, r9 + 48u);
  const uint32_t offset = static_cast<uint32_t>((idx + (idx << 1)) << 4);
  constexpr uint32_t kTableBase = 0x84029AB8u;
  constexpr uint32_t kSlot4Ptr = kTableBase + 4u;
  const uint32_t target = ReadBE32(base, offset + kSlot4Ptr);
  ctx.r4.u64 = target;
  ctx.r5.u64 = offset;
  ctx.r6.u64 = static_cast<uint64_t>(idx) + static_cast<uint64_t>(idx << 1);
  ctx.r7.s64 = static_cast<int32_t>(kSlot4Ptr);
  ctx.r8.s64 = static_cast<int32_t>(0x84030000u);
  ctx.r9.u64 = r9;
  ctx.r10.u64 = static_cast<uint32_t>(idx << 1);
  ctx.r11.u64 = idx;
  if (target == 0) {
    static uint32_t logged = 0;
    if (logged++ < 8) {
      REXLOG_WARN("[watchdogs] wd_dispatch_84029AB8_slot4 skipped zero/null dispatch (idx={}, target={:#010x})", idx, target);
    }
    return;
  }
  constexpr uint64_t kDispatchTableOff = 0x82000000ull + 0x21F0000ull;  // REX_IMAGE_BASE + REX_IMAGE_SIZE
  constexpr uint32_t kCodeBase = 0x82410000u;                           // REX_CODE_BASE
  constexpr uint32_t kCodeSpan = 0x1BA9CF4u + 0x10000u;                 // REX_CODE_SIZE + REX_THUNK_RESERVE_SIZE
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
      REXLOG_WARN("[watchdogs] wd_dispatch_84029AB8_slot4 unresolved target {:#010x} (idx={})", target, idx);
    }
    return;
  }
  fn(ctx, base);
}

void wd_fix_839C03E0(PPCContext& ctx, uint8_t* base) {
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
  wd_dispatch_84029AB8_slot4(ctx, base, r11);
}

void wd_fix_839BAF60(PPCContext& ctx, uint8_t* base) {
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
  wd_dispatch_84029AB8_slot4(ctx, base, r11);
}

void wd_fix_839BB1E8(PPCContext& ctx, uint8_t* base) {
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
  wd_dispatch_84029AB8_slot4(ctx, base, r11);
}

void wd_fix_839BABF0(PPCContext& ctx, uint8_t* base) {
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
  wd_dispatch_84029AB8_slot4(ctx, base, r11);
}

void wd_wrap_83715F88(PPCContext& ctx, uint8_t* base) {
  const uint32_t obj = ctx.r3.u32;
  if (obj != 0 && base[obj + 116] != 0) {
    uint32_t be_cur = 0;
    uint32_t be_tgt = 0;
    std::memcpy(&be_cur, base + obj + 104, 4);
    std::memcpy(&be_tgt, base + obj + 108, 4);
    const uint32_t cur = __builtin_bswap32(be_cur);
    const uint32_t tgt = __builtin_bswap32(be_tgt);
    if (tgt > cur && (tgt - cur) > 2u) {
      const uint32_t clamped = cur + 2u;
      const uint32_t be_clamped = __builtin_bswap32(clamped);
      std::memcpy(base + obj + 108, &be_clamped, 4);
      static uint32_t logged = 0;
      if (logged++ < 8) {
        REXLOG_INFO("[watchdogs] sub_83715F88 external-sync catch-up clamped: cur={} tgt={} -> {}", cur, tgt, clamped);
      }
      __imp__sub_83715F88(ctx, base);
      uint32_t be_after = 0;
      std::memcpy(&be_after, base + obj + 108, 4);
      if (__builtin_bswap32(be_after) == clamped) {
        std::memcpy(base + obj + 108, &be_tgt, 4);
      }
      return;
    }
  }
  __imp__sub_83715F88(ctx, base);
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
      {0x839C03E0u, &wd_fix_839C03E0},
      {0x839BAF60u, &wd_fix_839BAF60},
      {0x839BB1E8u, &wd_fix_839BB1E8},
      {0x839BABF0u, &wd_fix_839BABF0},
      {0x826E19A8u, &wd_thunk_826E19A8},
      {0x831B12A8u, &wd_thunk_831B12A8},
      {0x8321F160u, &wd_thunk_8321F160},
      {0x833ABFA0u, &wd_thunk_833ABFA0},
      {0x8377B6F8u, &wd_thunk_8377B6F8},
      {0x83A92C98u, &wd_thunk_83A92C98},
      {0x83EB2430u, &wd_thunk_83EB2430},
      {0x83715F88u, &wd_wrap_83715F88},
      {0x82A61358u, &wd_thunk_blr},
      {0x82AAB994u, &wd_thunk_blr},
      {0x82AB634Cu, &wd_thunk_blr},
      {0x82D14DF8u, &wd_thunk_blr},
      {0x82D6AE28u, &wd_thunk_blr},
      {0x82D6B13Cu, &wd_thunk_blr},
      {0x82D6B170u, &wd_thunk_blr},
      {0x82DFEEDCu, &wd_thunk_blr},
      {0x82E22684u, &wd_thunk_blr},
      {0x82E227E4u, &wd_thunk_blr},
      {0x83717BF8u, &wd_thunk_blr},
      {0x839BABECu, &wd_thunk_blr},
      {0x839BAC50u, &wd_thunk_blr},
      {0x839BAF58u, &wd_thunk_blr},
      {0x839BAFB4u, &wd_thunk_blr},
      {0x839BB1E0u, &wd_thunk_blr},
      {0x839BB23Cu, &wd_thunk_blr},
      {0x839BB288u, &wd_thunk_blr},
      {0x839C03DCu, &wd_thunk_blr},
      {0x839C0438u, &wd_thunk_blr},
      {0x839C0488u, &wd_thunk_blr},
      {0x83B22934u, &wd_thunk_blr},
      {0x83BFC708u, &wd_thunk_blr},
      {0x83CAB28Cu, &wd_thunk_blr},
      {0x83CAB2FCu, &wd_thunk_blr},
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
