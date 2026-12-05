// Native Nintendo Switch fast kernel synchronization primitives.
// Services unnamed Xbox 360 Event and Semaphore handles in a fixed 4096-slot table
// backed directly by libnx Mutex/CondVar, avoiding ObjectTable contention and std::mutex overhead.
// Compiled with -fno-lto so --wrap=__imp__Nt* definitions remain visible to the linker under LTO.

#if defined(__SWITCH__)

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/kernel/guest_block_hook.h>
#include <rex/ppc.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xobject.h>
#include <rex/system/xthread.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include <switch.h>

REXCVAR_DEFINE_BOOL(watchdogs_switch_fast_sync, true, "WatchDogs/Performance",
                    "Service unnamed Xbox 360 Event and Semaphore handles directly via libnx Mutex/CondVar")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

constexpr uint32_t kMaxSlots = 4096u;
constexpr uint32_t kHandleTag = 0xE8000000u;
constexpr uint32_t kHandleTagMask = 0xFC000003u;

constexpr uint32_t kStatusSuccess = 0x00000000u;
constexpr uint32_t kStatusTimeout = 258u;
constexpr uint32_t kStatusInvalidHandle = 0xC0000008u;
constexpr uint32_t kStatusInvalidParameter = 0xC000000Du;
constexpr uint32_t kStatusSemaphoreLimitExceeded = 0xC0000047u;

enum class SyncKind : uint8_t {
  kFree = 0,
  kSem = 1,
  kManualEvent = 2,
  kAutoEvent = 3,
};

struct alignas(64) SyncSlot {
  Mutex mtx = 0;
  CondVar cv = 0;
  uint32_t gen = 1;
  uint32_t ref_count = 0;
  int32_t count = 0;
  int32_t max_count = 0;
  uint32_t waiters = 0;
  std::atomic<uint32_t> multi_refs{0};
  SyncKind kind = SyncKind::kFree;
};

SyncSlot g_slots[kMaxSlots]{};
Mutex g_alloc_mtx = 0;
uint16_t g_free_stack[kMaxSlots]{};
uint32_t g_free_top = 0;
uint32_t g_next_fresh = 0;

Mutex g_multi_mtx = 0;
CondVar g_multi_cv = 0;
uint64_t g_multi_seq = 0;

inline bool FastSyncEnabled() noexcept {
  static const bool on = REXCVAR_GET(watchdogs_switch_fast_sync);
  return on;
}

inline bool IsFastHandle(uint32_t h) noexcept {
  return (h & kHandleTagMask) == kHandleTag;
}

inline uint32_t SlotIndex(uint32_t h) noexcept {
  return (h >> 2) & 0xFFFu;
}

inline uint32_t HandleGen(uint32_t h) noexcept {
  return (h >> 14) & 0xFFFu;
}

inline uint32_t MakeHandle(uint32_t idx, uint32_t gen) noexcept {
  return kHandleTag | ((gen & 0xFFFu) << 14) | ((idx & 0xFFFu) << 2);
}

inline uint32_t ReadBe32(const uint8_t* base, uint32_t va) noexcept {
  uint32_t v = 0;
  std::memcpy(&v, base + va, sizeof(v));
  return __builtin_bswap32(v);
}

inline uint64_t ReadBe64(const uint8_t* base, uint32_t va) noexcept {
  uint64_t v = 0;
  std::memcpy(&v, base + va, sizeof(v));
  return __builtin_bswap64(v);
}

inline void WriteBe32(uint8_t* base, uint32_t va, uint32_t v) noexcept {
  const uint32_t be = __builtin_bswap32(v);
  std::memcpy(base + va, &be, sizeof(be));
}

inline void NotifyMultiWaiters(const SyncSlot& s) noexcept {
  if (s.multi_refs.load(std::memory_order_seq_cst) > 0u) {
    mutexLock(&g_multi_mtx);
    ++g_multi_seq;
    condvarWakeAll(&g_multi_cv);
    mutexUnlock(&g_multi_mtx);
  }
}

struct MultiRefGuard {
  const uint32_t* handles;
  uint32_t count;
  MultiRefGuard(const uint32_t* h, uint32_t n) noexcept : handles(h), count(n) {
    for (uint32_t i = 0; i < count; ++i) {
      if (IsFastHandle(handles[i]))
        g_slots[SlotIndex(handles[i])].multi_refs.fetch_add(1u, std::memory_order_seq_cst);
    }
  }
  ~MultiRefGuard() {
    for (uint32_t i = 0; i < count; ++i) {
      if (IsFastHandle(handles[i]))
        g_slots[SlotIndex(handles[i])].multi_refs.fetch_sub(1u, std::memory_order_relaxed);
    }
  }
};

inline bool ParseTimeoutNs(const uint8_t* base, uint32_t timeout_va, bool& has_timeout,
                           uint64_t& timeout_ns) noexcept {
  if (!timeout_va) {
    has_timeout = false;
    timeout_ns = 0;
    return true;
  }
  has_timeout = true;
  const int64_t raw = static_cast<int64_t>(ReadBe64(base, timeout_va));
  if (raw == 0) {
    timeout_ns = 0;
    return true;
  }
  if (raw < 0) {
    const uint64_t rel_100ns = (raw == INT64_MIN) ? (uint64_t(INT64_MAX) + 1ull) : uint64_t(-raw);
    timeout_ns = (rel_100ns > UINT64_MAX / 100ull) ? UINT64_MAX : rel_100ns * 100ull;
    return true;
  }
  const uint64_t now_100ns = rex::chrono::Clock::QueryGuestSystemTime();
  if (uint64_t(raw) <= now_100ns) {
    timeout_ns = 0;
    return true;
  }
  const uint64_t diff = uint64_t(raw) - now_100ns;
  timeout_ns = (diff > UINT64_MAX / 100ull) ? UINT64_MAX : diff * 100ull;
  return true;
}

inline uint64_t ComputeDeadlineTicks(uint64_t timeout_ns) noexcept {
  const uint64_t now = armGetSystemTick();
  const uint64_t max_ns = 3600ull * 1000000000ull;
  const uint64_t clamped_ns = std::min(timeout_ns, max_ns);
  return now + armNsToTicks(clamped_ns);
}

inline uint32_t AllocSlot(SyncKind kind, int32_t initial_count, int32_t max_count) noexcept {
  mutexLock(&g_alloc_mtx);
  uint32_t idx = kMaxSlots;
  if (g_free_top > 0u) {
    idx = g_free_stack[--g_free_top];
  } else if (g_next_fresh < kMaxSlots) {
    idx = g_next_fresh++;
  }
  if (idx >= kMaxSlots) {
    mutexUnlock(&g_alloc_mtx);
    return 0u;
  }
  SyncSlot& s = g_slots[idx];
  mutexLock(&s.mtx);
  s.kind = kind;
  s.ref_count = 1u;
  s.count = initial_count;
  s.max_count = max_count;
  s.waiters = 0u;
  const uint32_t gen = s.gen;
  mutexUnlock(&s.mtx);
  mutexUnlock(&g_alloc_mtx);
  return MakeHandle(idx, gen);
}

inline bool TryConsumeLocked(SyncSlot& s) noexcept {
  if (s.count <= 0)
    return false;
  if (s.kind == SyncKind::kAutoEvent || s.kind == SyncKind::kSem)
    --s.count;
  return true;
}

inline bool TryWaitAllFast(const uint32_t* handles, uint32_t count, bool& invalid) noexcept {
  uint32_t unique_idx[64];
  uint32_t unique_n = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t idx = SlotIndex(handles[i]);
    bool dup = false;
    for (uint32_t j = 0; j < unique_n; ++j) {
      if (unique_idx[j] == idx) {
        dup = true;
        break;
      }
    }
    if (!dup)
      unique_idx[unique_n++] = idx;
  }
  std::sort(unique_idx, unique_idx + unique_n);
  for (uint32_t i = 0; i < unique_n; ++i)
    mutexLock(&g_slots[unique_idx[i]].mtx);

  bool all_ready = true;
  invalid = false;
  for (uint32_t i = 0; i < count; ++i) {
    const SyncSlot& s = g_slots[SlotIndex(handles[i])];
    if (s.kind == SyncKind::kFree || s.gen != HandleGen(handles[i])) {
      invalid = true;
      all_ready = false;
      break;
    }
    if (s.count <= 0) {
      all_ready = false;
    }
  }
  if (all_ready) {
    // Verify repeated semaphore/auto-event handles have enough counts before consuming.
    int32_t needed[64] = {};
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t idx = SlotIndex(handles[i]);
      const SyncSlot& s = g_slots[idx];
      if (s.kind == SyncKind::kAutoEvent || s.kind == SyncKind::kSem) {
        for (uint32_t j = 0; j < unique_n; ++j) {
          if (unique_idx[j] == idx) {
            ++needed[j];
            if (needed[j] > s.count)
              all_ready = false;
            break;
          }
        }
      }
    }
    if (all_ready) {
      for (uint32_t j = 0; j < unique_n; ++j) {
        if (needed[j] > 0)
          g_slots[unique_idx[j]].count -= needed[j];
      }
    }
  }
  for (uint32_t i = unique_n; i > 0; --i)
    mutexUnlock(&g_slots[unique_idx[i - 1]].mtx);
  return all_ready;
}

inline uint32_t WaitSingleFast(uint32_t handle, uint32_t alertable, const uint8_t* base,
                               uint32_t timeout_va) noexcept {
  const uint32_t idx = SlotIndex(handle);
  const uint32_t gen = HandleGen(handle);
  SyncSlot& s = g_slots[idx];

  mutexLock(&s.mtx);
  if (s.kind == SyncKind::kFree || s.gen != gen) {
    mutexUnlock(&s.mtx);
    return kStatusInvalidHandle;
  }
  if (TryConsumeLocked(s)) {
    mutexUnlock(&s.mtx);
    return kStatusSuccess;
  }
  bool has_timeout = false;
  uint64_t timeout_ns = 0;
  ParseTimeoutNs(base, timeout_va, has_timeout, timeout_ns);
  if (has_timeout && timeout_ns == 0) {
    mutexUnlock(&s.mtx);
    return kStatusTimeout;
  }
  mutexUnlock(&s.mtx);

  // Publish any held renderer draws before blocking the guest thread.
  rex::kernel::RunGuestBlockHook();

  const uint64_t deadline = has_timeout ? ComputeDeadlineTicks(timeout_ns) : 0;
  mutexLock(&s.mtx);
  if (s.kind == SyncKind::kFree || s.gen != gen) {
    mutexUnlock(&s.mtx);
    return kStatusInvalidHandle;
  }
  if (TryConsumeLocked(s)) {
    mutexUnlock(&s.mtx);
    return kStatusSuccess;
  }
  ++s.waiters;
  uint32_t status = kStatusSuccess;
  for (;;) {
    if (s.kind == SyncKind::kFree || s.gen != gen) {
      status = kStatusInvalidHandle;
      break;
    }
    if (TryConsumeLocked(s)) {
      status = kStatusSuccess;
      break;
    }
    if (has_timeout) {
      const uint64_t now = armGetSystemTick();
      if (now >= deadline) {
        status = kStatusTimeout;
        break;
      }
      uint64_t rem_ns = armTicksToNs(deadline - now);
      if (alertable && rem_ns > 10000000ull)
        rem_ns = 10000000ull;
      (void)condvarWaitTimeout(&s.cv, &s.mtx, std::max<uint64_t>(rem_ns, 1000ull));
    } else if (alertable) {
      (void)condvarWaitTimeout(&s.cv, &s.mtx, 10000000ull);
    } else {
      (void)condvarWait(&s.cv, &s.mtx);
    }
    if (alertable && rex::system::XThread::IsInThread()) {
      mutexUnlock(&s.mtx);
      rex::system::XThread::GetCurrentThread()->DeliverAPCs();
      mutexLock(&s.mtx);
    }
  }
  --s.waiters;
  mutexUnlock(&s.mtx);
  return status;
}

}  // namespace

extern "C" {

void __real___imp__NtCreateEvent(PPCContext& ctx, uint8_t* base);
void __real___imp__NtCreateSemaphore(PPCContext& ctx, uint8_t* base);
void __real___imp__NtSetEvent(PPCContext& ctx, uint8_t* base);
void __real___imp__NtClearEvent(PPCContext& ctx, uint8_t* base);
void __real___imp__NtReleaseSemaphore(PPCContext& ctx, uint8_t* base);
void __real___imp__NtWaitForSingleObjectEx(PPCContext& ctx, uint8_t* base);
void __real___imp__NtWaitForMultipleObjectsEx(PPCContext& ctx, uint8_t* base);
void __real___imp__NtDuplicateObject(PPCContext& ctx, uint8_t* base);
void __real___imp__NtClose(PPCContext& ctx, uint8_t* base);

__attribute__((used)) void __wrap___imp__NtCreateEvent(PPCContext& ctx, uint8_t* base) {
  if (FastSyncEnabled()) {
    const uint32_t obj_attr = ctx.r4.u32;
    const uint32_t name_ptr = obj_attr ? ReadBe32(base, obj_attr + 4u) : 0u;
    if (name_ptr == 0u) {
      const SyncKind kind = (ctx.r5.u32 == 0u) ? SyncKind::kManualEvent : SyncKind::kAutoEvent;
      const int32_t init = ctx.r6.u32 ? 1 : 0;
      const uint32_t h = AllocSlot(kind, init, 1);
      if (h != 0u) {
        if (ctx.r3.u32)
          WriteBe32(base, ctx.r3.u32, h);
        ctx.r3.u64 = kStatusSuccess;
        return;
      }
    }
  }
  __real___imp__NtCreateEvent(ctx, base);
}

__attribute__((used)) void __wrap___imp__NtCreateSemaphore(PPCContext& ctx, uint8_t* base) {
  if (FastSyncEnabled()) {
    const uint32_t obj_attr = ctx.r4.u32;
    const uint32_t name_ptr = obj_attr ? ReadBe32(base, obj_attr + 4u) : 0u;
    if (name_ptr == 0u) {
      const int32_t initial = ctx.r5.s32;
      const int32_t maximum = ctx.r6.s32;
      if (maximum <= 0 || initial < 0 || initial > maximum) {
        if (ctx.r3.u32)
          WriteBe32(base, ctx.r3.u32, 0u);
        ctx.r3.u64 = kStatusInvalidParameter;
        return;
      }
      const uint32_t h = AllocSlot(SyncKind::kSem, initial, maximum);
      if (h != 0u) {
        if (ctx.r3.u32)
          WriteBe32(base, ctx.r3.u32, h);
        ctx.r3.u64 = kStatusSuccess;
        return;
      }
    }
  }
  __real___imp__NtCreateSemaphore(ctx, base);
}

__attribute__((used)) void __wrap___imp__NtSetEvent(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!IsFastHandle(handle)) {
    __real___imp__NtSetEvent(ctx, base);
    return;
  }
  SyncSlot& s = g_slots[SlotIndex(handle)];
  mutexLock(&s.mtx);
  if ((s.kind != SyncKind::kManualEvent && s.kind != SyncKind::kAutoEvent) || s.gen != HandleGen(handle)) {
    mutexUnlock(&s.mtx);
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const int32_t prev = s.count;
  s.count = 1;
  if (s.kind == SyncKind::kManualEvent) {
    if (s.waiters > 0u)
      condvarWakeAll(&s.cv);
  } else if (s.waiters > 0u) {
    condvarWakeOne(&s.cv);
  }
  mutexUnlock(&s.mtx);
  NotifyMultiWaiters(s);
  if (ctx.r4.u32)
    WriteBe32(base, ctx.r4.u32, static_cast<uint32_t>(prev));
  ctx.r3.u64 = kStatusSuccess;
}

__attribute__((used)) void __wrap___imp__NtClearEvent(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!IsFastHandle(handle)) {
    __real___imp__NtClearEvent(ctx, base);
    return;
  }
  SyncSlot& s = g_slots[SlotIndex(handle)];
  mutexLock(&s.mtx);
  if ((s.kind != SyncKind::kManualEvent && s.kind != SyncKind::kAutoEvent) || s.gen != HandleGen(handle)) {
    mutexUnlock(&s.mtx);
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  s.count = 0;
  mutexUnlock(&s.mtx);
  ctx.r3.u64 = kStatusSuccess;
}

__attribute__((used)) void __wrap___imp__NtReleaseSemaphore(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!IsFastHandle(handle)) {
    __real___imp__NtReleaseSemaphore(ctx, base);
    return;
  }
  const int32_t release_count = ctx.r4.s32;
  const uint32_t prev_ptr = ctx.r5.u32;
  SyncSlot& s = g_slots[SlotIndex(handle)];
  mutexLock(&s.mtx);
  if (s.kind != SyncKind::kSem || s.gen != HandleGen(handle)) {
    mutexUnlock(&s.mtx);
    if (prev_ptr)
      WriteBe32(base, prev_ptr, 0u);
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const int32_t prev = s.count;
  if (release_count <= 0) {
    mutexUnlock(&s.mtx);
    if (prev_ptr)
      WriteBe32(base, prev_ptr, static_cast<uint32_t>(prev));
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  if (int64_t(s.count) + int64_t(release_count) > int64_t(s.max_count)) {
    mutexUnlock(&s.mtx);
    if (prev_ptr)
      WriteBe32(base, prev_ptr, static_cast<uint32_t>(prev));
    ctx.r3.u64 = kStatusSemaphoreLimitExceeded;
    return;
  }
  s.count += release_count;
  if (s.waiters > 0u) {
    if (release_count == 1)
      condvarWakeOne(&s.cv);
    else
      condvarWakeAll(&s.cv);
  }
  mutexUnlock(&s.mtx);
  NotifyMultiWaiters(s);
  if (prev_ptr)
    WriteBe32(base, prev_ptr, static_cast<uint32_t>(prev));
  ctx.r3.u64 = kStatusSuccess;
}

__attribute__((used)) void __wrap___imp__NtWaitForSingleObjectEx(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!IsFastHandle(handle)) {
    __real___imp__NtWaitForSingleObjectEx(ctx, base);
    return;
  }
  ctx.r3.u64 = WaitSingleFast(handle, ctx.r5.u32, base, ctx.r6.u32);
}

__attribute__((used)) void __wrap___imp__NtWaitForMultipleObjectsEx(PPCContext& ctx, uint8_t* base) {
  const uint32_t count = ctx.r3.u32;
  const uint32_t handles_va = ctx.r4.u32;
  const uint32_t wait_type = ctx.r5.u32;  // 0 = WaitAll, 1 = WaitAny
  const uint32_t wait_mode = ctx.r6.u32;
  const uint32_t alertable = ctx.r7.u32;
  const uint32_t timeout_va = ctx.r8.u32;

  if (count == 0u || count > 64u || !handles_va || wait_type > 1u) {
    __real___imp__NtWaitForMultipleObjectsEx(ctx, base);
    return;
  }
  uint32_t handles[64];
  uint32_t fast_count = 0;
  for (uint32_t i = 0; i < count; ++i) {
    handles[i] = ReadBe32(base, handles_va + i * 4u);
    if (IsFastHandle(handles[i]))
      ++fast_count;
  }
  if (fast_count == 0u) {
    __real___imp__NtWaitForMultipleObjectsEx(ctx, base);
    return;
  }
  if (count == 1u) {
    ctx.r3.u64 = WaitSingleFast(handles[0], alertable, base, timeout_va);
    return;
  }

  bool has_timeout = false;
  uint64_t timeout_ns = 0;
  ParseTimeoutNs(base, timeout_va, has_timeout, timeout_ns);
  const uint64_t deadline = has_timeout ? ComputeDeadlineTicks(timeout_ns) : 0;

  // All handles are fast handles: wait cleanly on g_multi_cv without polling.
  if (fast_count == count) {
    auto try_once = [&](uint32_t& out_status) -> bool {
      if (wait_type == 1u) {  // WaitAny
        for (uint32_t i = 0; i < count; ++i) {
          SyncSlot& s = g_slots[SlotIndex(handles[i])];
          mutexLock(&s.mtx);
          if (s.kind == SyncKind::kFree || s.gen != HandleGen(handles[i])) {
            mutexUnlock(&s.mtx);
            out_status = kStatusInvalidParameter;
            return true;
          }
          if (TryConsumeLocked(s)) {
            mutexUnlock(&s.mtx);
            out_status = kStatusSuccess + i;
            return true;
          }
          mutexUnlock(&s.mtx);
        }
        return false;
      }
      bool invalid = false;
      if (TryWaitAllFast(handles, count, invalid)) {
        out_status = kStatusSuccess;
        return true;
      }
      if (invalid) {
        out_status = kStatusInvalidParameter;
        return true;
      }
      return false;
    };

    uint32_t status = kStatusSuccess;
    if (try_once(status)) {
      ctx.r3.u64 = status;
      return;
    }
    if (has_timeout && timeout_ns == 0) {
      ctx.r3.u64 = kStatusTimeout;
      return;
    }
    rex::kernel::RunGuestBlockHook();

    MultiRefGuard guard(handles, count);
    for (;;) {
      mutexLock(&g_multi_mtx);
      const uint64_t seq = g_multi_seq;
      mutexUnlock(&g_multi_mtx);

      if (try_once(status)) {
        ctx.r3.u64 = status;
        return;
      }
      if (has_timeout) {
        const uint64_t now = armGetSystemTick();
        if (now >= deadline) {
          ctx.r3.u64 = kStatusTimeout;
          return;
        }
        uint64_t rem_ns = armTicksToNs(deadline - now);
        if (alertable && rem_ns > 10000000ull)
          rem_ns = 10000000ull;
        mutexLock(&g_multi_mtx);
        if (g_multi_seq == seq)
          (void)condvarWaitTimeout(&g_multi_cv, &g_multi_mtx, std::max<uint64_t>(rem_ns, 1000ull));
        mutexUnlock(&g_multi_mtx);
      } else if (alertable) {
        mutexLock(&g_multi_mtx);
        if (g_multi_seq == seq)
          (void)condvarWaitTimeout(&g_multi_cv, &g_multi_mtx, 10000000ull);
        mutexUnlock(&g_multi_mtx);
      } else {
        mutexLock(&g_multi_mtx);
        if (g_multi_seq == seq)
          (void)condvarWait(&g_multi_cv, &g_multi_mtx);
        mutexUnlock(&g_multi_mtx);
      }
      if (alertable && rex::system::XThread::IsInThread())
        rex::system::XThread::GetCurrentThread()->DeliverAPCs();
    }
  }

  // Defensive mixed-handle fallback (WaitAny / WaitAll combining fast and kernel handles).
  rex::kernel::RunGuestBlockHook();
  if (wait_type == 1u) {
    for (;;) {
      for (uint32_t i = 0; i < count; ++i) {
        if (IsFastHandle(handles[i])) {
          SyncSlot& s = g_slots[SlotIndex(handles[i])];
          mutexLock(&s.mtx);
          if (s.kind == SyncKind::kFree || s.gen != HandleGen(handles[i])) {
            mutexUnlock(&s.mtx);
            ctx.r3.u64 = kStatusInvalidParameter;
            return;
          }
          if (TryConsumeLocked(s)) {
            mutexUnlock(&s.mtx);
            ctx.r3.u64 = kStatusSuccess + i;
            return;
          }
          mutexUnlock(&s.mtx);
        } else {
          auto obj = rex::system::kernel_state()->object_table()->LookupObject<rex::system::XObject>(handles[i]);
          if (!obj) {
            ctx.r3.u64 = kStatusInvalidParameter;
            return;
          }
          uint64_t zero = 0;
          const uint32_t res = obj->Wait(3, wait_mode, alertable, &zero);
          if (res == kStatusSuccess) {
            ctx.r3.u64 = kStatusSuccess + i;
            return;
          }
          if (res != kStatusTimeout) {
            ctx.r3.u64 = res;
            return;
          }
        }
      }
      if (has_timeout && armGetSystemTick() >= deadline) {
        ctx.r3.u64 = kStatusTimeout;
        return;
      }
      if (alertable && rex::system::XThread::IsInThread())
        rex::system::XThread::GetCurrentThread()->DeliverAPCs();
      svcSleepThread(250000);
    }
  }
  // Mixed WaitAll: wait on each non-fast kernel handle, then wait on all fast handles.
  uint32_t fast_handles[64];
  uint32_t fast_n = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (IsFastHandle(handles[i])) {
      fast_handles[fast_n++] = handles[i];
      continue;
    }
    auto obj = rex::system::kernel_state()->object_table()->LookupObject<rex::system::XObject>(handles[i]);
    if (!obj) {
      ctx.r3.u64 = kStatusInvalidParameter;
      return;
    }
    uint64_t rel = 0;
    uint64_t* ptr = nullptr;
    if (has_timeout) {
      const uint64_t now = armGetSystemTick();
      if (now >= deadline) {
        ctx.r3.u64 = kStatusTimeout;
        return;
      }
      const uint64_t rem_100ns = std::max<uint64_t>(1ull, armTicksToNs(deadline - now) / 100ull);
      rel = static_cast<uint64_t>(-static_cast<int64_t>(rem_100ns));
      ptr = &rel;
    }
    const uint32_t res = obj->Wait(3, wait_mode, alertable, ptr);
    if (res != kStatusSuccess) {
      ctx.r3.u64 = res;
      return;
    }
  }
  MultiRefGuard mixed_guard(fast_handles, fast_n);
  for (;;) {
    mutexLock(&g_multi_mtx);
    const uint64_t seq = g_multi_seq;
    mutexUnlock(&g_multi_mtx);
    bool invalid = false;
    if (TryWaitAllFast(fast_handles, fast_n, invalid)) {
      ctx.r3.u64 = kStatusSuccess;
      return;
    }
    if (invalid) {
      ctx.r3.u64 = kStatusInvalidParameter;
      return;
    }
    if (has_timeout) {
      const uint64_t now = armGetSystemTick();
      if (now >= deadline) {
        ctx.r3.u64 = kStatusTimeout;
        return;
      }
      uint64_t rem_ns = armTicksToNs(deadline - now);
      if (alertable && rem_ns > 10000000ull)
        rem_ns = 10000000ull;
      mutexLock(&g_multi_mtx);
      if (g_multi_seq == seq)
        (void)condvarWaitTimeout(&g_multi_cv, &g_multi_mtx, std::max<uint64_t>(rem_ns, 1000ull));
      mutexUnlock(&g_multi_mtx);
    } else if (alertable) {
      mutexLock(&g_multi_mtx);
      if (g_multi_seq == seq)
        (void)condvarWaitTimeout(&g_multi_cv, &g_multi_mtx, 10000000ull);
      mutexUnlock(&g_multi_mtx);
    } else {
      mutexLock(&g_multi_mtx);
      if (g_multi_seq == seq)
        (void)condvarWait(&g_multi_cv, &g_multi_mtx);
      mutexUnlock(&g_multi_mtx);
    }
    if (alertable && rex::system::XThread::IsInThread())
      rex::system::XThread::GetCurrentThread()->DeliverAPCs();
  }
}

__attribute__((used)) void __wrap___imp__NtDuplicateObject(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!IsFastHandle(handle)) {
    __real___imp__NtDuplicateObject(ctx, base);
    return;
  }
  const uint32_t new_handle_ptr = ctx.r4.u32;
  const uint32_t options = ctx.r5.u32;
  SyncSlot& s = g_slots[SlotIndex(handle)];
  mutexLock(&s.mtx);
  if (s.kind == SyncKind::kFree || s.gen != HandleGen(handle)) {
    mutexUnlock(&s.mtx);
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  if ((options & 1u) == 0u)  // not DUPLICATE_CLOSE_SOURCE
    ++s.ref_count;
  mutexUnlock(&s.mtx);
  if (new_handle_ptr)
    WriteBe32(base, new_handle_ptr, handle);
  ctx.r3.u64 = kStatusSuccess;
}

__attribute__((used)) void __wrap___imp__NtClose(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!IsFastHandle(handle)) {
    __real___imp__NtClose(ctx, base);
    return;
  }
  const uint32_t idx = SlotIndex(handle);
  SyncSlot& s = g_slots[idx];
  mutexLock(&s.mtx);
  if (s.kind == SyncKind::kFree || s.gen != HandleGen(handle)) {
    mutexUnlock(&s.mtx);
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  if (s.ref_count > 1u) {
    --s.ref_count;
    mutexUnlock(&s.mtx);
    ctx.r3.u64 = kStatusSuccess;
    return;
  }
  s.ref_count = 0u;
  s.kind = SyncKind::kFree;
  s.count = 0;
  s.gen = (s.gen + 1u) & 0xFFFu;
  if (s.gen == 0u)
    s.gen = 1u;
  if (s.waiters > 0u)
    condvarWakeAll(&s.cv);
  mutexUnlock(&s.mtx);
  NotifyMultiWaiters(s);
  mutexLock(&g_alloc_mtx);
  g_free_stack[g_free_top++] = static_cast<uint16_t>(idx);
  mutexUnlock(&g_alloc_mtx);
  ctx.r3.u64 = kStatusSuccess;
}

}  // extern "C"

#endif  // __SWITCH__
