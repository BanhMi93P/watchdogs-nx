/**
 * @file    gpu/d3d/hooks/device.cpp
 * @brief   Device lifecycle hooks: creation and release, the command ring,
 *          fences, command buffer recording and Swap.
 *
 * The command ring is a stub, as in reblue: m_pRing points at a scratch block
 * that KickOff simply rewinds, and none of the hooked D3D calls writes packets
 * (d3d_native.h). The renderer consumes D3D's API-level state instead (the
 * device's constant/packet shadows and the hooked state-setting and draw calls).
 *
 * The renderer runs on its own thread (render_thread.h). KickOff and Swap
 * queue the end of a batch of work and its fence, which completes once the
 * render thread has read the batch's data; D3D's fence waits wait for that
 * (BlockOnFence_hook), and Swap waits when the game gets a frame too far ahead.
 */
#include <rex/frame_latency.h>  // banjo-nx (2026-10-19)
#include "renut_engine/gpu/stage_census.h"  // blur-nx (2026-11-17, the Renut audit's census)
#include "renut_engine/gpu/host_batch.h"  // blur-nx (2026-11-18, the Renut host batch)
#include "renut_engine/display_sync.h"
#include "renut_engine/gpu/render/pipeline.h"  // banjo-nx (2026-10-20): SyncPipelineListLocked
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/hook.h>
#include <rex/system/thread_state.h>  // sasrt-nx (2026-12-03): sasrt_diag_fence_callers

#include "renut_engine/gpu/banjo_renut_tuning.h"  // banjo-nx: CountFenceQuery
#include "renut_engine/gpu/banjo_renut_checks.h"  // banjo-nx (package 27c): QueueKickFlush
#include "renut_engine/gpu/banjo_renut_select.h"
#if defined(__SWITCH__)
#include "renut_engine/gpu/banjo_renut_deko3d.h"  // S4ep2-XBLA-nx: PrepareListedVariants (Switch builds only)
#endif
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/ppc.h>
#include <rex/system/xvideo.h>
#include <rex/types.h>

#include "renut_engine/perf/frame_stats.h"
#include "renut_engine/gpu/guest/callbacks.h"
#include "renut_engine/gpu/guest/command_buffers.h"
#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/guest/guest_records.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/backend/memory_report.h"
#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/gpu/backend/video.h"

#include <rex/cvar.h>

// banjo-nx (2026-10-20, from sa2-nx): the SDK's Switch core layout (sdk/src/system/xthread.cpp).
extern "C" uint32_t RexSetGuestThreadCoreLayout(int main_core, uint32_t others_mask, int others_preferred);
void renutFrameLimit();  // katamari_keys.cpp: the player's frame_cap
void renutSetPresentationInterval(uint32_t interval);  // katamari_keys.cpp (pgr3-nx): frame_cap "Game"
extern std::atomic<uint64_t> g_banjo_game_frames;  // katamari_keys.cpp: game frames swapped (D3DDevice_Swap_hook)

// Port 169 (from fnxf_xiii): see D3DDevice_Swap_hook. Accuracy, so off by default.
REXCVAR_DEFINE_BOOL(banjo_renut_scaler_crop, false, "Banjo/Enhancements",
                    "The scaler's source rect (Swap's D3DVIDEO_SCALER_PARAMETERS, or the device's own copy) picks the "
                    "part of the front buffer scanned out: a game that renders below 720p into a corner of it was shown "
                    "whole. The device's copy is at its XDK's offset (0x3584 here, the base's SetScalerParameters). "
                    "false: the whole front buffer, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// Port 161 (from fnxf_xiii, its note of 2026-11-05): see D3DDevice_Swap_hook's present closure.
REXCVAR_DEFINE_BOOL(banjo_renut_bookkeeping_after_present, true, "Banjo/Enhancements",
                    "The render thread's frame bookkeeping (texture and stream-cache frames, the resolution latch, the "
                    "memory report, the idle pipelines and spare buffers) after the frame's present, while the GPU "
                    "draws it (fnxf_xiii: 15-37 ms spikes in it held the submit back and the frame missed its refresh). "
                    "false: before the present, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// banjo-nx (2026-10-20, from sa2-nx's sa2_renut_core_layout): see D3DDevice_Swap_hook.
REXCVAR_DEFINE_BOOL(banjo_renut_core_layout, false, "Banjo/Enhancements",
                    "Renut's renderer on the Switch: at the first Swap the guest main thread (N&B's drawing thread, the "
                    "one that calls Direct3D) is pinned to core 0 and every other guest thread gets cores 1-2 "
                    "preferring 2 (the render thread is on core 1 at a higher priority), so no game thread time-slices "
                    "with it (Horizon slices a core's threads of one priority in 10 ms). sa2-nx: render thread 12.5 -> "
                    "11.5 ms and game thread 17.6 -> 17.3 ms with its other items. OFF by default since package 36q: in "
                    "Ryujinx it hung the first Swap in 4 of 12 runs (RexSetGuestThreadCoreLayout re-masking running threads "
                    "under the object table's lock); configs/banjo_renut_core_layout_on.toml to try it on the console")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

using namespace renut::gpu;

// Kernel exports the device code uses.
// Watch Dogs TU4 (XDK 2.0.21256.16384): GetCurrentThreadId is sub_82422188 (`lwz r11,256(r13); lwz r3,332(r11); blr`).
REX_IMPORT(__imp__sub_82422188, GuestGetCurrentThreadId, u32());
REX_IMPORT(__imp__RtlInitializeCriticalSection, RtlInitializeCriticalSection, void(u32));
REX_IMPORT(__imp__KeQueryPerformanceFrequency, KeQueryPerformanceFrequency, u32());
REX_IMPORT(__imp__KeGetCurrentProcessType, KeGetCurrentProcessType, u32());
REX_IMPORT(__imp__VdGetCurrentDisplayGamma, VdGetCurrentDisplayGamma, void(u32, u32));

// Port 441 (2026-11-30; Theft4-NX's R3: GTA IV ran its console runs with a 1 MiB sink, its guest physical memory short).
REXCVAR_DEFINE_INT32(renut_ring_sink_mb, 4, "Renut",
                     "The guest ring sink's size in MiB (where the game's inline packet writers write): 1 to 16. A port "
                     "short of guest physical memory can take 1, as Theft4-NX did. 4: as before")
    .range(1, 16)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(watchdogs_perf_preset, "off", "WatchDogs/Performance",
                      "Disrupt Engine CRenderConfig preset: off, balanced, performance.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(watchdogs_disable_paraboloid_reflections, false, "WatchDogs/Performance",
                    "Set CRenderConfig DisableParaboloidReflection=1 when watchdogs_perf_preset != off.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(watchdogs_disable_depth_prepass, false, "WatchDogs/Performance",
                    "Set CRenderDepthPassConfig::DepthPassMode (+956) = 0 (none) so opaque/G-buffer passes write depth "
                    "directly without cloning solid draws into a Z-prepass.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(watchdogs_spots_cast_shadows, true, "WatchDogs/Performance",
                    "Keep CRenderShadowConfig::SpotsCastShadows (+2076) enabled. false: skip dynamic spotlight shadow "
                    "map passes while preserving 100% of deferred spotlight lighting.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(watchdogs_trim_far_traffic, true, "WatchDogs/Performance",
                    "Trim distant ambient CTrafficConfig vehicle/pedestrian spawn/despawn radii and "
                    "CCivilianOptimizationSettings slicing when watchdogs_perf_preset != off (preserves mission overrides).")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

bool g_gamma_piecewise = false;  // halo3-nx (2026-11-03): which form the device's gamma ramp is in (Video::NoteGameGamma)

// Scratch space packets go to: the inline writers in N&B's own code (D3D's
// header helpers), which reserve against m_pRingGuarantee. Large enough for
// the biggest single reservation; the guarantee margin is what inline writers
// assume is free without calling KickOff.
// Port 441 (renut_ring_sink_mb): the sink's size, read once (4 MiB by default, as before).
// Port 455 (2026-11-30): latched in a plain word (0: not read yet), not a guarded static: RewindRing reads it at every
// KickOff, Swap and command buffer on the game's thread.
std::atomic<u32> g_ring_sink_size{0};
u32 RingSinkSize() {
  u32 size = g_ring_sink_size.load(std::memory_order_relaxed);
  if (!size) [[unlikely]] {
    size = u32(std::clamp(int(REXCVAR_GET(renut_ring_sink_mb)), 1, 16)) << 20;
    g_ring_sink_size.store(size, std::memory_order_relaxed);
  }
  return size;
}
constexpr u32 kRingSinkGuaranteeMargin = 256u << 10;
static_assert(kRingSinkGuaranteeMargin < (1u << 20), "port 441: the margin fits the smallest sink");
// Scratch handed out for inline data (RingBufferDeviceAllocate), reused in a
// circle: nothing reads it either.
constexpr u32 kRingDataSize = 1u << 20;

// CDevice-private state Direct3D_CreateDevice (0x82634990) sets up, as byte
// offsets into the device allocation.
// Byte whose 0x80 bit marks a device without GPU hardware (its device-type-2
// path sets it); D3D's code skips hardware work for it.
constexpr u32 kDeviceOffsetFlags = 11068;  // Watch Dogs XDK 21256 (native::off::Flags)
constexpr u8 kDeviceFlagNoHardware = 0x80;
// Byte whose 0x2 bit makes CDevice::SetFence write each fence's
// completion value itself instead of waiting for the GPU to. The title device
// runs without it once created: its fences complete on the render thread.
constexpr u32 kDeviceOffsetFlags2 = 11069;  // Watch Dogs XDK 21256 (native::off::Flags1)
constexpr u8 kDeviceFlagImmediateFences = 0x02;
// Pointer to the completed-fence word IsFencePending / BlockOnFence read.
constexpr u32 kDeviceOffsetFenceCompletion = 11024;  // Watch Dogs XDK 21256 (native::off::FenceCompletion)
// Nonzero while a KickOff is in progress (BlockOnFence does not kick then).
constexpr u32 kDeviceOffsetInKickOff = 13600;  // Watch Dogs XDK 21256 (sub_8241D8C0)
// Side buffer (0x12C0 bytes) every device gets.
constexpr u32 kDeviceOffsetSideBuffer = 17136;  // Watch Dogs XDK 21256 (native::off::SideBuffer)
constexpr u32 kSideBufferSize = 0x12C0;
// Set to -1 by the device-type-2 path.
constexpr u32 kDeviceOffsetsMinusOne[] = {21968, 21972, 15340};
constexpr u32 kDeviceTypeNoHardware = 2;
constexpr u32 kDeviceOffsetGlobalQword = 11008;
constexpr u32 kGlobalQwordVa = 0x84082700;
// Hardware-path fields: two critical sections, QueryPerformanceFrequency and
// its reciprocal as floats, and words set to -1.
constexpr u32 kDeviceOffsetCriticalSection0 = 15348;
constexpr u32 kDeviceOffsetCriticalSection1 = 15376;
constexpr u32 kDeviceOffsetPerfFrequency = 21996;
constexpr u32 kDeviceOffsetTitleMinusOne = 23792;
// Import slot holding the address of the kernel's VdGlobalDevice variable (xboxkrnl:0x1be; 0x82000A64 is VdGlobalXamDevice).
constexpr u32 kVdGlobalDeviceImportSlot = 0x82000A68;
// The device's gamma (+0x3C30 here: red, green, blue, 256 words each) for the display to pick up.
constexpr u32 kDeviceOffsetGammaRamp = 0x3C30;
// SetScalerParameters' copy of the scaler parameters (+0x3730 = 14128 in sub_824DE5F8),
// and the word StoreGamma ORs 2 into (+0x42DC = 17116 in sub_824D5450).
constexpr u32 kDeviceOffsetScalerParameters = 0x3730;
constexpr u32 kDeviceOffsetGammaUpdateFlags = 0x42DC;
// dmc_devil-nx: the private fields d3d_native.h names too, checked to be one place (equality, not values).
static_assert(kDeviceOffsetFlags == native::off::Flags);
static_assert(kDeviceOffsetFlags2 == native::off::Flags1);
static_assert(kDeviceOffsetFenceCompletion == native::off::FenceCompletion);
static_assert(kDeviceOffsetSideBuffer == native::off::SideBuffer);

constexpr u32 kE_OUTOFMEMORY = 0x8007000Eu;

u32 g_ring_sink = 0;
u32 g_ring_data = 0;
std::atomic<u32> g_ring_data_offset{0};

// Device blocks of released devices, for the next Direct3D_CreateDevice (the
// records heap never frees physical blocks). N&B creates and releases a pair
// of no-hardware devices around every section it loads.
std::mutex g_free_devices_mutex;
std::vector<u32> g_free_devices;

void WriteU32(u8 *device_bytes, u32 offset, u32 value) {
  *reinterpret_cast<be_u32 *>(device_bytes + offset) = value;
}

u32 LoadGuestU32(u32 va) {
  const auto *p = GuestPtr<const be_u32>(va);
  return p ? u32(*p) : 0;
}

bool IsValidGuestPtrVa(u32 va) {
  return va >= 0x00100000u && va < 0xF0000000u && (va & 3u) == 0;
}

i32 LoadCfgI32(const u8 *p, u32 off) {
  return i32(u32(*reinterpret_cast<const be_u32 *>(p + off)));
}

void StoreCfgI32(u8 *p, u32 off, i32 v) {
  *reinterpret_cast<be_u32 *>(p + off) = u32(v);
}

float LoadCfgF32(const u8 *p, u32 off) {
  return std::bit_cast<float>(u32(*reinterpret_cast<const be_u32 *>(p + off)));
}

void StoreCfgF32(u8 *p, u32 off, float v) {
  *reinterpret_cast<be_u32 *>(p + off) = std::bit_cast<u32>(v);
}

u32 LoadCfgU32(const u8 *p, u32 off) {
  return u32(*reinterpret_cast<const be_u32 *>(p + off));
}

u16 LoadCfgU16(const u8 *p, u32 off) {
  return u16(*reinterpret_cast<const be_u16 *>(p + off));
}

constexpr u32 kGuestRenderConfigGlobalVa = 0x8413FA30u;
constexpr u32 kGuestRendererGlobalVa = 0x8413F390u;
constexpr u32 kGuestEngineConfigGlobalVa = 0x84128968u;
constexpr u32 kGuestRealtreeConfigGlobalVa = 0x8412AFD4u;
constexpr u32 kGuestTrafficConfigGlobalVa = 0x84110C4Cu;
constexpr u32 kVtEngineConfig = 0x82165E64u;
constexpr u32 kVtEngineServicesConfig = 0x8218794Cu;
constexpr u32 kVtHiResResourceLoaderConfig = 0x821876ECu;
constexpr u32 kVtPhysicConfig = 0x82165E20u;
constexpr u32 kVtPhysicQuality = 0x82164DD4u;
constexpr u32 kVtRealtreeConfig = 0x82170490u;
constexpr u32 kVtRealtreeSub = 0x8216FB38u;
constexpr u32 kVtRenderConfig = 0x82204518u;
constexpr u32 kVtRenderer = 0x821CDE50u;
constexpr u32 kVtRainSplashes = 0x822042A0u;
constexpr u32 kVtQuality = 0x822042F0u;
constexpr u32 kVtPostFx = 0x82204094u;
constexpr u32 kVtDepthPass = 0x82203D00u;
constexpr u32 kVtTextureConfig = 0x822040E0u;
constexpr u32 kVtWater = 0x82204130u;
constexpr u32 kVtParaboloid = 0x82203E3Cu;
constexpr u32 kVtVegetation = 0x8220417Cu;
constexpr u32 kVtTerrain = 0x82204344u;
constexpr u32 kVtGeometryLod = 0x8220447Cu;
constexpr u32 kVtLodDithering = 0x82203E98u;
constexpr u32 kVtShadow = 0x82204394u;
constexpr u32 kVtRoad = 0x822044CCu;
constexpr u32 kVtParticles = 0x82203F30u;
constexpr u32 kVtDeferredFX = 0x82203F7Cu;
constexpr u32 kVtTrafficConfig = 0x82108E20u;
constexpr u32 kVtLaneBrowser = 0x821039A8u;
constexpr u32 kVtSpawnBlob = 0x82103A48u;
constexpr u32 kVtCivilianOptSettings = 0x8219C1C4u;
constexpr u32 kVtWorldConfig = 0x821656BCu;
constexpr u32 kVtAntiPortal = 0x82204048u;
constexpr u32 kVtFakeTrafficGlobalSettings = 0x821B6164u;

std::mutex g_wd_preset_mutex;
std::atomic<int8_t> g_wd_preset_mode{-1};  // -1 uninit, 0 off, 1 balanced, 2 performance
std::atomic<int8_t> g_wd_disable_para{-1};
std::atomic<int8_t> g_wd_disable_depth_prepass{-1};
std::atomic<int8_t> g_wd_spots_cast_shadows{-1};
std::atomic<int8_t> g_wd_trim_far_traffic{-1};
u32 g_wd_patched_cfg = 0;
u32 g_wd_patched_copy = 0;
u32 g_wd_patched_engine_cfg = 0;
u32 g_wd_patched_realtree_cfg = 0;
u32 g_wd_patched_services_cfg = 0;
u32 g_wd_patched_traffic_cfg = 0;
u32 g_wd_patched_civ_opt = 0;
u32 g_wd_patched_world_rings_buf = 0;
float g_wd_world_ring_target[16] = {};
u32 g_wd_world_ring_count = 0;
u32 g_wd_patched_fake_traffic = 0;
float g_wd_expected_lod_scale = -1.0f;
bool g_wd_sizes_locked = false;

int8_t WatchdogsPerfPresetMode() {
  int8_t m = g_wd_preset_mode.load(std::memory_order_acquire);
  if (m < 0) {
    std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
    m = g_wd_preset_mode.load(std::memory_order_relaxed);
    if (m < 0) {
      const std::string p = REXCVAR_GET(watchdogs_perf_preset);
      m = (p == "performance") ? 2 : (p == "balanced" ? 1 : 0);
      g_wd_preset_mode.store(m, std::memory_order_release);
    }
  }
  return m;
}

bool WatchdogsDisableParaboloid() {
  int8_t v = g_wd_disable_para.load(std::memory_order_relaxed);
  if (v < 0) {
    v = REXCVAR_GET(watchdogs_disable_paraboloid_reflections) ? 1 : 0;
    g_wd_disable_para.store(v, std::memory_order_relaxed);
  }
  return v != 0;
}

bool WatchdogsDisableDepthPrepass() {
  int8_t v = g_wd_disable_depth_prepass.load(std::memory_order_relaxed);
  if (v < 0) {
    v = REXCVAR_GET(watchdogs_disable_depth_prepass) ? 1 : 0;
    g_wd_disable_depth_prepass.store(v, std::memory_order_relaxed);
  }
  return v != 0;
}

bool WatchdogsSpotsCastShadows() {
  int8_t v = g_wd_spots_cast_shadows.load(std::memory_order_relaxed);
  if (v < 0) {
    v = REXCVAR_GET(watchdogs_spots_cast_shadows) ? 1 : 0;
    g_wd_spots_cast_shadows.store(v, std::memory_order_relaxed);
  }
  return v != 0;
}

bool WatchdogsTrimFarTraffic() {
  int8_t v = g_wd_trim_far_traffic.load(std::memory_order_relaxed);
  if (v < 0) {
    v = REXCVAR_GET(watchdogs_trim_far_traffic) ? 1 : 0;
    g_wd_trim_far_traffic.store(v, std::memory_order_relaxed);
  }
  return v != 0;
}

bool IsWatchdogsRenderConfigPatched(const u8 *ptr, bool perf, bool disable_paraboloid, bool disable_depth_prepass,
                                    bool spots_cast_shadows, float expected_lod) {
  if (!ptr || expected_lod <= 0.0f || u32(LoadCfgI32(ptr, 0)) != kVtRenderConfig)
    return false;
  if (LoadCfgI32(ptr, 820 + 96) != 1 || LoadCfgI32(ptr, 1744 + 296) != 0 ||
      LoadCfgI32(ptr, 1168 + 12) != (disable_paraboloid ? 1 : 0))
    return false;
  if (u32(LoadCfgI32(ptr, 1680)) == kVtLodDithering && LoadCfgI32(ptr, 1680 + 12) != 1)
    return false;
  if (u32(LoadCfgI32(ptr, 1256)) == kVtVegetation && LoadCfgI32(ptr, 1256 + 28) != 0)
    return false;
  if (disable_depth_prepass && u32(LoadCfgI32(ptr, 944)) == kVtDepthPass && LoadCfgI32(ptr, 944 + 12) != 0)
    return false;
  if (perf && !spots_cast_shadows && LoadCfgI32(ptr, 1744 + 332) != 0)
    return false;
  return std::abs(LoadCfgF32(ptr, 1408 + 60) - expected_lod) < 1e-3f;
}

bool PatchWatchdogsEngineConfig(u8 *cfg, u32 va, const char *tag, bool perf) {
  if (!cfg || u32(LoadCfgI32(cfg, 0)) != kVtEngineConfig)
    return false;
  if (u32(LoadCfgI32(cfg, 8)) != kVtPhysicConfig || u32(LoadCfgI32(cfg, 44)) != kVtPhysicQuality)
    return false;
  const u32 o_sn = u32(LoadCfgI32(cfg, 52)), o_sh = u32(LoadCfgI32(cfg, 56));
  const u32 o_rn = u32(LoadCfgI32(cfg, 60)), o_rh = u32(LoadCfgI32(cfg, 64));
  const u32 o_pn = u32(LoadCfgI32(cfg, 68)), o_ph = u32(LoadCfgI32(cfg, 72));
  const u32 o_bdn = u32(LoadCfgI32(cfg, 76)), o_bdh = u32(LoadCfgI32(cfg, 80));
  const u32 o_bsn = u32(LoadCfgI32(cfg, 84)), o_bsh = u32(LoadCfgI32(cfg, 88));
  const float o_tn = LoadCfgF32(cfg, 92), o_th = LoadCfgF32(cfg, 96);

  const u32 n_sn = std::min<u32>(o_sn, perf ? 20u : 30u), n_sh = std::min<u32>(o_sh, perf ? 10u : 15u);
  const u32 n_rn = std::min<u32>(o_rn, perf ? 6u : 8u), n_rh = std::min<u32>(o_rh, perf ? 3u : 4u);
  const u32 n_pn = std::min<u32>(o_pn, perf ? 20u : 25u), n_ph = std::min<u32>(o_ph, perf ? 12u : 16u);
  const u32 n_bdn = std::min<u32>(o_bdn, perf ? 48u : 70u), n_bdh = std::min<u32>(o_bdh, perf ? 24u : 36u);
  const u32 n_bsn = std::min<u32>(o_bsn, perf ? 16u : 24u), n_bsh = std::min<u32>(o_bsh, perf ? 12u : 20u);
  const float n_tn = (o_tn > 0.1f) ? std::min(o_tn, perf ? 3.5f : 4.5f) : o_tn;
  const float n_th = (o_th > 0.1f) ? std::min(o_th, perf ? 5.0f : 6.0f) : o_th;

  const bool changed = (n_sn != o_sn || n_sh != o_sh || n_rn != o_rn || n_rh != o_rh ||
                        n_pn != o_pn || n_ph != o_ph || n_bdn != o_bdn || n_bdh != o_bdh ||
                        n_bsn != o_bsn || n_bsh != o_bsh || n_tn != o_tn || n_th != o_th);
  StoreCfgI32(cfg, 52, i32(n_sn));
  StoreCfgI32(cfg, 56, i32(n_sh));
  StoreCfgI32(cfg, 60, i32(n_rn));
  StoreCfgI32(cfg, 64, i32(n_rh));
  StoreCfgI32(cfg, 68, i32(n_pn));
  StoreCfgI32(cfg, 72, i32(n_ph));
  StoreCfgI32(cfg, 76, i32(n_bdn));
  StoreCfgI32(cfg, 80, i32(n_bdh));
  StoreCfgI32(cfg, 84, i32(n_bsn));
  StoreCfgI32(cfg, 88, i32(n_bsh));
  StoreCfgF32(cfg, 92, n_tn);
  StoreCfgF32(cfg, 96, n_th);
  if (changed || g_wd_patched_engine_cfg != va) {
    RGPU_INFO("[renut] WatchDogs CEngineConfig::CPhysicConfig {} ({:#010x}): "
              "Simple {}/{}->{}/{} Ragdoll {}/{}->{}/{} Pickup {}/{}->{}/{} "
              "BrkDyn {}/{}->{}/{} BrkStat {}/{}->{}/{} PhysMs {:.1f}/{:.1f}->{:.1f}/{:.1f}",
              tag, va, o_sn, o_sh, n_sn, n_sh, o_rn, o_rh, n_rn, n_rh, o_pn, o_ph, n_pn, n_ph,
              o_bdn, o_bdh, n_bdn, n_bdh, o_bsn, o_bsh, n_bsn, n_bsh, o_tn, o_th, n_tn, n_th);
  }
  if (u32(LoadCfgI32(cfg, 100)) == kVtWorldConfig) {
    const u32 ring_buf_va = LoadCfgU32(cfg, 108);
    const u32 ring_cnt = LoadCfgU32(cfg, 112) >> 14;
    if (IsValidGuestPtrVa(ring_buf_va) && ring_cnt >= 2u && ring_cnt <= 16u) {
      if (u8 *rings = GuestPtr<u8>(ring_buf_va)) {
        if (ring_buf_va != g_wd_patched_world_rings_buf || ring_cnt != g_wd_world_ring_count) {
          float orig_r[4] = {};
          for (u32 i = 0; i < ring_cnt; ++i) {
            const float cur = LoadCfgF32(rings, i * 4u);
            if (i < 4u)
              orig_r[i] = cur;
            float target = cur;
            if (i >= 1u && cur > 128.0f && cur < 5000.0f && std::isfinite(cur)) {
              target = std::max(128.0f, cur * (perf ? 0.78f : 0.88f));
              StoreCfgF32(rings, i * 4u, target);
            }
            g_wd_world_ring_target[i] = target;
          }
          g_wd_patched_world_rings_buf = ring_buf_va;
          g_wd_world_ring_count = ring_cnt;
          RGPU_INFO("[renut] WatchDogs CEngineConfig::CWorldConfig {} ({:#010x}) rings={}: "
                    "({:.1f},{:.1f},{:.1f},{:.1f})->({:.1f},{:.1f},{:.1f},{:.1f})",
                    tag, ring_buf_va, ring_cnt,
                    orig_r[0], orig_r[1], orig_r[2], orig_r[3],
                    g_wd_world_ring_target[0], g_wd_world_ring_target[1],
                    ring_cnt > 2u ? g_wd_world_ring_target[2] : 0.0f,
                    ring_cnt > 3u ? g_wd_world_ring_target[3] : 0.0f);
        } else {
          for (u32 i = 1u; i < ring_cnt; ++i) {
            const float cur = LoadCfgF32(rings, i * 4u);
            if (cur > g_wd_world_ring_target[i] + 1.0f && std::isfinite(cur))
              StoreCfgF32(rings, i * 4u, g_wd_world_ring_target[i]);
          }
        }
      }
    }
  }
  return true;
}

bool PatchWatchdogsRealtreeConfig(u8 *cfg, u32 va, const char *tag, bool perf) {
  if (!cfg || u32(LoadCfgI32(cfg, 0)) != kVtRealtreeConfig)
    return false;
  constexpr u32 kSlots[6] = {12u, 96u, 180u, 264u, 348u, 432u};  // Custom, Ultra, High, Med, Low, Active
  const bool low_ok = u32(LoadCfgI32(cfg, 348u)) == kVtRealtreeSub;
  const bool act_ok = u32(LoadCfgI32(cfg, 432u)) == kVtRealtreeSub;
  if (!low_ok || !act_ok)
    return false;
  const float low_leaves = LoadCfgF32(cfg, 348u + 72u);
  const float act_leaves = LoadCfgF32(cfg, 432u + 72u);
  const float act_sh_leaves = LoadCfgF32(cfg, 432u + 76u);
  const u32 low_budget = u32(LoadCfgI32(cfg, 348u + 24u));
  const u32 act_budget = u32(LoadCfgI32(cfg, 432u + 24u));
  const bool copy_low = (low_leaves >= 0.05f && low_leaves <= 2.0f &&
                         std::isfinite(LoadCfgF32(cfg, 348u + 12u)) &&
                         std::isfinite(LoadCfgF32(cfg, 348u + 16u)));
  u32 patched_slots = 0;
  for (u32 off : kSlots) {
    if (u32(LoadCfgI32(cfg, off)) != kVtRealtreeSub)
      continue;
    if (copy_low && off != 348u)
      std::memcpy(cfg + off + 8u, cfg + 348u + 8u, 76u);
    if (perf) {
      const i32 budget = LoadCfgI32(cfg, off + 24u);
      if (budget > 125000)
        StoreCfgI32(cfg, off + 24u, 125000);  // BudgetSimulation
    }
    const float r_s = LoadCfgF32(cfg, off + 28u);
    const float r_m = LoadCfgF32(cfg, off + 32u);
    const float r_l = LoadCfgF32(cfg, off + 36u);
    if (r_s > (perf ? 1.5f : 2.0f)) StoreCfgF32(cfg, off + 28u, perf ? 1.5f : 2.0f);
    if (r_m > (perf ? 1.0f : 1.5f)) StoreCfgF32(cfg, off + 32u, perf ? 1.0f : 1.5f);
    if (r_l > (perf ? 0.5f : 0.75f)) StoreCfgF32(cfg, off + 36u, perf ? 0.5f : 0.75f);
    const float lv = LoadCfgF32(cfg, off + 72u);
    const float slv = LoadCfgF32(cfg, off + 76u);
    if (lv > (perf ? 0.65f : 0.80f)) StoreCfgF32(cfg, off + 72u, perf ? 0.65f : 0.80f);
    if (slv > (perf ? 0.30f : 0.50f)) StoreCfgF32(cfg, off + 76u, perf ? 0.30f : 0.50f);
    ++patched_slots;
  }
  RGPU_INFO("[renut] WatchDogs CRealtreeConfig {} ({:#010x}) slots={} copyLow={}: "
            "TreeLOD={:.2f}/{:.2f} PlantLOD={:.2f}/{:.2f} Budget={}/{} "
            "Leaves {:.2f}->{:.2f} ShLeaves {:.2f}->{:.2f}",
            tag, va, patched_slots, copy_low ? 1 : 0,
            LoadCfgF32(cfg, 348u + 12u), LoadCfgF32(cfg, 432u + 12u),
            LoadCfgF32(cfg, 348u + 16u), LoadCfgF32(cfg, 432u + 16u),
            low_budget, LoadCfgI32(cfg, 432u + 24u), act_leaves, LoadCfgF32(cfg, 432u + 72u),
            act_sh_leaves, LoadCfgF32(cfg, 432u + 76u));
  return patched_slots > 0;
}

bool PatchWatchdogsEngineServicesConfig(u8 *cfg, u32 va, const char *tag, bool perf) {
  if (!cfg || u32(LoadCfgI32(cfg, 0)) != kVtEngineServicesConfig ||
      u32(LoadCfgI32(cfg, 96)) != kVtHiResResourceLoaderConfig)
    return false;
  const float o_rad = LoadCfgF32(cfg, 104);
  const float o_int = LoadCfgF32(cfg, 108);
  const float n_rad = perf && o_rad > 10.0f && std::isfinite(o_rad) ? std::min(o_rad, 28.0f) : o_rad;
  const float n_int = perf && o_int > 0.05f && std::isfinite(o_int) ? std::max(o_int, 2.0f) : o_int;
  StoreCfgF32(cfg, 104, n_rad);  // CHiResResourceLoaderConfig::DefaultRadius
  StoreCfgF32(cfg, 108, n_int);  // CHiResResourceLoaderConfig::UpdateInterval
  if (n_rad != o_rad || n_int != o_int || g_wd_patched_services_cfg != va) {
    RGPU_INFO("[renut] WatchDogs CEngineServicesConfig::HiResLoader {} ({:#010x}): "
              "DefaultRadius {:.1f}->{:.1f} UpdateInterval {:.2f}->{:.2f}",
              tag, va, o_rad, n_rad, o_int, n_int);
  }
  return true;
}

bool PatchOneWatchdogsRenderConfig(u8 *cfg, u32 va, const char *tag, bool perf, bool disable_paraboloid,
                                   bool allow_tex_size, float &out_lod_scale) {
  if (!cfg)
    return false;
  const u32 vt_root = u32(LoadCfgI32(cfg, 0));
  const u32 vt_spl = u32(LoadCfgI32(cfg, 468));
  const u32 vt_qual = u32(LoadCfgI32(cfg, 620));
  const u32 vt_ap = u32(LoadCfgI32(cfg, 748));
  const u32 vt_post = u32(LoadCfgI32(cfg, 820));
  const u32 vt_depth = u32(LoadCfgI32(cfg, 944));
  const u32 vt_water = u32(LoadCfgI32(cfg, 1088));
  const u32 vt_para = u32(LoadCfgI32(cfg, 1168));
  const u32 vt_veg = u32(LoadCfgI32(cfg, 1256));
  const u32 vt_terr = u32(LoadCfgI32(cfg, 1348));
  const u32 vt_geom = u32(LoadCfgI32(cfg, 1408));
  const u32 vt_dith = u32(LoadCfgI32(cfg, 1680));
  const u32 vt_shad = u32(LoadCfgI32(cfg, 1744));
  const u32 vt_road = u32(LoadCfgI32(cfg, 2272));
  const u32 vt_part = u32(LoadCfgI32(cfg, 2388));
  const u32 vt_dfx = u32(LoadCfgI32(cfg, 2448));
  if (vt_root != kVtRenderConfig || vt_qual != kVtQuality || vt_post != kVtPostFx ||
      vt_para != kVtParaboloid || vt_terr != kVtTerrain || vt_geom != kVtGeometryLod ||
      vt_shad != kVtShadow) {
    static std::atomic<uint8_t> warned{0};
    if (warned.exchange(1, std::memory_order_relaxed) == 0) {
      RGPU_WARN("[renut] WatchDogs CRenderConfig {} ({:#010x}) vtable mismatch: root={:#x} qual={:#x} post={:#x} "
                "para={:#x} terr={:#x} geom={:#x} shad={:#x}",
                tag, va, vt_root, vt_qual, vt_post, vt_para, vt_terr, vt_geom, vt_shad);
    }
    return false;
  }

  // Snapshot original values for diagnostics
  const i32 o_ssao = LoadCfgI32(cfg, 820 + 84);
  const i32 o_fog_hr = LoadCfgI32(cfg, 820 + 96);
  const i32 o_dof = LoadCfgI32(cfg, 820 + 32);
  const i32 o_mb = LoadCfgI32(cfg, 820 + 36);
  const i32 o_fxaa = LoadCfgI32(cfg, 820 + 80);
  const i32 o_depth_mode = (vt_depth == kVtDepthPass) ? LoadCfgI32(cfg, 944 + 12) : -1;
  const i32 o_depth_pass = (vt_depth == kVtDepthPass) ? LoadCfgI32(cfg, 944 + 16) : -1;
  const i32 o_depth_alpha = (vt_depth == kVtDepthPass) ? LoadCfgI32(cfg, 944 + 20) : -1;
  const i32 o_spots_sh = LoadCfgI32(cfg, 1744 + 332);
  const bool disable_depth_prepass = WatchdogsDisableDepthPrepass();
  const bool spots_cast_shadows = WatchdogsSpotsCastShadows();
  const float o_lod = LoadCfgF32(cfg, 1408 + 60);
  const float o_kill = LoadCfgF32(cfg, 1408 + 68);
  const float o_trees = LoadCfgF32(cfg, 1408 + 52);
  const float o_leaves = LoadCfgF32(cfg, 1408 + 44);
  const float o_scene_min = LoadCfgF32(cfg, 1408 + 132);
  const float o_bld_kill = LoadCfgF32(cfg, 1408 + 172);
  const float o_bld_world_kill = LoadCfgF32(cfg, 1408 + 176);
  const float o_bld_sw = LoadCfgF32(cfg, 1408 + 180);
  const i32 o_casc = LoadCfgI32(cfg, 1744 + 52);
  const i32 o_sh_sz = LoadCfgI32(cfg, 1744 + 280);
  const i32 o_csm_sz = LoadCfgI32(cfg, 1744 + 284);
  const i32 o_fsm_sz = LoadCfgI32(cfg, 1744 + 408);
  const i32 o_soft = LoadCfgI32(cfg, 1744 + 296);
  const i32 o_sh_blur = LoadCfgI32(cfg, 1744 + 380);
  const i32 o_lr_dis = LoadCfgI32(cfg, 1744 + 440);
  const float o_sun0 = LoadCfgF32(cfg, 1744 + 56);
  const float o_sun1 = LoadCfgF32(cfg, 1744 + 60);
  const float o_sun2 = LoadCfgF32(cfg, 1744 + 64);
  const float o_sun3 = LoadCfgF32(cfg, 1744 + 68);

  // Root (+0): preserves DisableDynamicLigths (+76), DisableLightEffects (+88), LightProbesMinAmbient (+368..404),
  // UsePreBlendHistogram (+416) untouched for full night brightness & lighting.
  StoreCfgF32(cfg, 128, std::min(LoadCfgF32(cfg, 128), perf ? 4.0f : 8.0f));  // FacadeBackfaceCullingMinDistance
  if (perf)
    StoreCfgI32(cfg, 260, 0);  // ClustersZPassMaxLOD (LOD0 only in Z-prepass)
  StoreCfgI32(cfg, 316, 1);    // DisableTerrainDecalDepth
  if (perf)
    StoreCfgI32(cfg, 320, 1);  // DisableWaterDepth
  if (allow_tex_size && perf) {
    const i32 whf = LoadCfgI32(cfg, 2548);
    if (whf > 256)
      StoreCfgI32(cfg, 2548, 256);  // WaterHeightfieldTextureSize
  }

  // RainSplashes (+468) — preserves HDR (+572) untouched
  if (vt_spl == kVtRainSplashes && perf) {
    StoreCfgI32(cfg, 468 + 120, 0);  // RenderSplashes
  }

  // Environment/Quality (+620) — preserves DisableSky (+640) untouched
  StoreCfgI32(cfg, 620 + 40, 0);  // HighQualityParticles
  StoreCfgI32(cfg, 620 + 44, 0);  // HighQualityEnvironmentDOF
  StoreCfgI32(cfg, 620 + 48, 0);  // RainLighting
  if (perf) {
    StoreCfgI32(cfg, 620 + 28, 0);  // RainNumSplashesPerSecond
    StoreCfgI32(cfg, 620 + 36, 1);  // DisableGodRayCloudMasking
    StoreCfgI32(cfg, 620 + 56, std::min(LoadCfgI32(cfg, 620 + 56), 1));  // HairMaxNumLights
    StoreCfgF32(cfg, 620 + 60, std::min(LoadCfgF32(cfg, 620 + 60), 10.0f));  // HairSpecularFadeDistance
    StoreCfgI32(cfg, 620 + 68, std::min(LoadCfgI32(cfg, 620 + 68), 1));  // SkinMaxNumLights
    StoreCfgF32(cfg, 620 + 72, std::min(LoadCfgF32(cfg, 620 + 72), 6.0f));   // SkinSpecularFadeDistance
    StoreCfgI32(cfg, 620 + 80, std::min(LoadCfgI32(cfg, 620 + 80), 2));  // ParticlesMaxNumLights
    StoreCfgF32(cfg, 620 + 84, std::min(LoadCfgF32(cfg, 620 + 84), 40.0f));  // ParticlesLightsFadeDistance
  }
  StoreCfgF32(cfg, 620 + 88, LoadCfgF32(cfg, 620 + 88) * (perf ? 0.6f : 0.8f));  // RainDensityFactor

  // AntiPortal (+748): main-viewport occlusion ONLY (+40 AntiPortalMinSizeShadows untouched)
  if (vt_ap == kVtAntiPortal && perf) {
    const float ap_kill = LoadCfgF32(cfg, 748 + 24);
    if (ap_kill > 0.0f && ap_kill < 1.5f && std::isfinite(ap_kill))
      StoreCfgF32(cfg, 748 + 24, 1.5f);  // AntiPortalKillDistanceScale
    const float ap_min = LoadCfgF32(cfg, 748 + 44);
    if (ap_min > 0.01f && std::isfinite(ap_min))
      StoreCfgF32(cfg, 748 + 44, std::max(0.01f, ap_min * 0.65f));  // AntiPortalMinSizeMainViewport
  }

  // PostFX/SSAO (+820) — preserves Post/ArtisticPost/StandardPost/UseCompactFPRenderTarget/UseColorGrading/PostFxHDR
  StoreCfgI32(cfg, 820 + 32, 0);            // DepthOfField
  StoreCfgI32(cfg, 820 + 36, 0);            // MotionBlur
  StoreCfgI32(cfg, 820 + 40, 0);            // VelocityMotionBlur
  StoreCfgI32(cfg, 820 + 76, 0);            // ProjectedClouds
  StoreCfgI32(cfg, 820 + 80, perf ? 0 : 1); // FXAAQualityLevel
  StoreCfgI32(cfg, 820 + 84, 0);            // UseSSAO
  StoreCfgI32(cfg, 820 + 96, 1);            // FogHalfRes

  // CRenderDepthPassConfig (+944, vt 0x821F4EE4): DepthPassMode (+12) is the real runtime Z-prepass gate
  // (0=none, 1=partial, 2=full); DepthPass (+16) is dead/unread. Skip alpha-test discard draws unconditionally.
  i32 new_depth_mode = o_depth_mode;
  if (vt_depth == kVtDepthPass) {
    if (disable_depth_prepass && o_depth_mode != 0) {
      StoreCfgI32(cfg, 944 + 12, 0);  // DepthPassMode = none (sub_835C84B0 enables G-buffer depth write)
      new_depth_mode = 0;
    }
    StoreCfgI32(cfg, 944 + 20, 0);  // DepthPassEnableAlpha
  }

  // Texture (+992)
  if (perf && u32(LoadCfgI32(cfg, 992)) == kVtTextureConfig) {
    StoreCfgI32(cfg, 992 + 20, 0);  // TextureFilteringQuality
  }

  // Water (+1088)
  if (vt_water == kVtWater) {
    StoreCfgF32(cfg, 1088 + 24, std::max(LoadCfgF32(cfg, 1088 + 24), perf ? 8.0f : 5.0f));  // WaterReflectionSizeThreshold
    StoreCfgI32(cfg, 1088 + 28, 0);  // WaterReflectionQuality
    StoreCfgI32(cfg, 1088 + 32, 1);  // DisableSplinesInReflection
    StoreCfgF32(cfg, 1088 + 36, std::min(LoadCfgF32(cfg, 1088 + 36), perf ? 0.45f : 0.65f));  // ReflectionMaxDistanceScaleModifier
    if (allow_tex_size) {
      const i32 target_wref = perf ? 256 : 384;
      if (LoadCfgI32(cfg, 1088 + 40) > target_wref)
        StoreCfgI32(cfg, 1088 + 40, target_wref);  // ReflectionTextureSizeX
      if (LoadCfgI32(cfg, 1088 + 44) > target_wref)
        StoreCfgI32(cfg, 1088 + 44, target_wref);  // ReflectionTextureSizeY
    }
    if (perf)
      StoreCfgI32(cfg, 1088 + 48, 0);  // WaterRefraction
  }

  // ParaboloidReflection (+1168)
  StoreCfgI32(cfg, 1168 + 12, disable_paraboloid ? 1 : 0);
  StoreCfgI32(cfg, 1168 + 16, 0);  // ParaboloidReflectionGeometryLevel
  StoreCfgF32(cfg, 1168 + 20, std::max(LoadCfgF32(cfg, 1168 + 20) * 2.0f, 6.0f));
  StoreCfgF32(cfg, 1168 + 24, std::min(LoadCfgF32(cfg, 1168 + 24), perf ? 0.35f : 0.55f));
  if (allow_tex_size) {
    const i32 para_sz = LoadCfgI32(cfg, 1168 + 32);
    if (para_sz > 128)
      StoreCfgI32(cfg, 1168 + 32, std::max(para_sz / 2, 128));
  }
  StoreCfgF32(cfg, 1168 + 36, std::max(LoadCfgF32(cfg, 1168 + 36), 96.0f));
  StoreCfgI32(cfg, 1168 + 56, 0);  // ParaboloidReflectionRenderDownward
  StoreCfgI32(cfg, 1168 + 60, 0);  // ParaboloidReflectionSampleShadow

  // Vegetation (+1256): exclude trees/clusters from far CSM cascades & disable displacement/collision spheres
  if (vt_veg == kVtVegetation) {
    StoreCfgI32(cfg, 1256 + 20, perf ? 0xE : 0x8);  // RealTreeCsmExcludeMask (cascade 0 only in perf)
    StoreCfgI32(cfg, 1256 + 24, perf ? 0xF : 0x8);  // ClusterCsmExcludeMask (exclude clutter from all cascades in perf)
    StoreCfgI32(cfg, 1256 + 28, 0);                 // VegetationDisplacementEnabled
    StoreCfgI32(cfg, 1256 + 44, 0);                 // VegetationCollisionSphereMaxCount
    StoreCfgF32(cfg, 1256 + 52, std::min(LoadCfgF32(cfg, 1256 + 52), perf ? 0.25f : 0.60f));  // VegetationWindDistanceScale
  }

  // Terrain (+1348)
  StoreCfgF32(cfg, 1348 + 20, LoadCfgF32(cfg, 1348 + 20) * (perf ? 0.40f : 0.78f));
  StoreCfgF32(cfg, 1348 + 24, std::min(LoadCfgF32(cfg, 1348 + 24) * (perf ? 0.32f : 0.75f), perf ? 150.0f : 420.0f));
  StoreCfgF32(cfg, 1348 + 28, std::min(LoadCfgF32(cfg, 1348 + 28) * (perf ? 0.35f : 0.75f), perf ? 32.0f : 75.0f));

  // Geometry/LOD (+1408)
  const float new_leaves = o_leaves * (perf ? 0.30f : 0.70f);
  const float new_trees = o_trees * (perf ? 0.32f : 0.72f);
  const float new_lod = o_lod * (perf ? 0.34f : 0.78f);
  const float new_kill = o_kill * (perf ? 0.26f : 0.74f);
  const float new_scene_min = std::max(o_scene_min * (perf ? 3.2f : 1.3f), perf ? 0.058f : 0.015f);
  const float new_bld_kill = std::min(o_bld_kill * (perf ? 0.22f : 0.80f), perf ? 155.0f : 600.0f);
  const float new_bld_world_kill = std::min(o_bld_world_kill, perf ? 145.0f : 550.0f);
  const float new_bld_sw = std::min(o_bld_sw * (perf ? 0.26f : 0.75f), perf ? 38.0f : 110.0f);
  StoreCfgF32(cfg, 1408 + 44, new_leaves);
  StoreCfgF32(cfg, 1408 + 48, std::min(LoadCfgF32(cfg, 1408 + 48), perf ? 22.0f : 60.0f));
  StoreCfgF32(cfg, 1408 + 52, new_trees);
  StoreCfgF32(cfg, 1408 + 56, LoadCfgF32(cfg, 1408 + 56) * (perf ? 0.34f : 0.78f));
  StoreCfgF32(cfg, 1408 + 60, new_lod);
  StoreCfgF32(cfg, 1408 + 68, new_kill);
  StoreCfgF32(cfg, 1408 + 72, std::min(LoadCfgF32(cfg, 1408 + 72), perf ? 0.35f : 0.75f));  // ClusterZoomFactorScale
  StoreCfgF32(cfg, 1408 + 76, LoadCfgF32(cfg, 1408 + 76) * (perf ? 0.20f : 0.65f));
  StoreCfgI32(cfg, 1408 + 80, std::min(LoadCfgI32(cfg, 1408 + 80), perf ? 24 : 80));
  StoreCfgI32(cfg, 1408 + 84, std::min(LoadCfgI32(cfg, 1408 + 84), perf ? 8 : 24));
  StoreCfgI32(cfg, 1408 + 96, std::max(LoadCfgI32(cfg, 1408 + 96), perf ? 2 : 1));   // RealtreeShadowMinLODLeaf
  StoreCfgI32(cfg, 1408 + 100, std::max(LoadCfgI32(cfg, 1408 + 100), perf ? 2 : 1)); // RealtreeShadowMinLODTrunk
  StoreCfgF32(cfg, 1408 + 104, std::max(LoadCfgF32(cfg, 1408 + 104), perf ? 0.060f : 0.02f));  // RealTreeLeafMinSize
  StoreCfgF32(cfg, 1408 + 112, std::max(LoadCfgF32(cfg, 1408 + 112), perf ? 0.060f : 0.02f));  // RealTreeNodeMinSize
  if (perf) {
    StoreCfgF32(cfg, 1408 + 128, std::max(LoadCfgF32(cfg, 1408 + 128), 0.105f));  // ClusterObjectMinSizeDetail
  } else {
    StoreCfgF32(cfg, 1408 + 128, std::max(LoadCfgF32(cfg, 1408 + 128), 0.03f));
  }
  const float sh_min_scale = perf ? 1.4f : 1.5f;  // Compensate higher main-view MinSize so shadow pass stays intact
  StoreCfgF32(cfg, 1408 + 116, std::max(LoadCfgF32(cfg, 1408 + 116), sh_min_scale));  // RealTreeMinSizeShadowScale
  StoreCfgF32(cfg, 1408 + 124, std::max(LoadCfgF32(cfg, 1408 + 124), sh_min_scale));  // ClusterMinSizeShadowScale
  StoreCfgF32(cfg, 1408 + 144, std::max(LoadCfgF32(cfg, 1408 + 144), sh_min_scale));  // SceneObjectMinSizeShadowScale
  StoreCfgF32(cfg, 1408 + 120, std::max(LoadCfgF32(cfg, 1408 + 120) * (perf ? 3.0f : 1.3f), perf ? 0.068f : 0.02f));
  StoreCfgF32(cfg, 1408 + 132, new_scene_min);
  StoreCfgF32(cfg, 1408 + 136, std::max(LoadCfgF32(cfg, 1408 + 136) * (perf ? 2.0f : 1.4f), perf ? 0.045f : 0.03f));
  StoreCfgF32(cfg, 1408 + 148, std::max(LoadCfgF32(cfg, 1408 + 148) * (perf ? 3.2f : 1.4f), perf ? 0.090f : 0.03f));
  StoreCfgF32(cfg, 1408 + 160, std::max(LoadCfgF32(cfg, 1408 + 160) * (perf ? 2.0f : 1.4f), perf ? 0.05f : 0.04f));
  StoreCfgF32(cfg, 1408 + 164, std::max(LoadCfgF32(cfg, 1408 + 164) * (perf ? 2.0f : 1.4f), perf ? 0.05f : 0.04f));
  StoreCfgF32(cfg, 1408 + 172, new_bld_kill);        // BuildingKillDistance
  StoreCfgF32(cfg, 1408 + 176, new_bld_world_kill);  // BuildingWorldKillDistance
  StoreCfgF32(cfg, 1408 + 180, new_bld_sw);          // BuildingSwitchDistance
  StoreCfgF32(cfg, 1408 + 184, std::min(LoadCfgF32(cfg, 1408 + 184) * (perf ? 0.16f : 0.70f), perf ? 90.0f : 480.0f));  // BuildingRoofSwitchDistance
  if (perf) {
    const float gr_start = LoadCfgF32(cfg, 1408 + 188);
    if (gr_start > 0.0f && std::isfinite(gr_start))
      StoreCfgF32(cfg, 1408 + 188, std::min(gr_start, 40.0f));  // BuildingLowResGrungeTexFadeStart
    const float gr_end = LoadCfgF32(cfg, 1408 + 192);
    if (gr_end > 0.0f && std::isfinite(gr_end))
      StoreCfgF32(cfg, 1408 + 192, std::min(gr_end, 80.0f));    // BuildingLowResGrungeTexFadeEnd
  }
  StoreCfgI32(cfg, 1408 + 196, 1);  // DisableClusterProjectedDecal
  const float decal_mul = perf ? 0.55f : 0.75f;
  for (u32 off = 200; off <= 216; off += 4) {
    const float v = LoadCfgF32(cfg, 1408 + off);
    if (v > 0.0f)
      StoreCfgF32(cfg, 1408 + off, v * decal_mul);
  }
  StoreCfgF32(cfg, 1408 + 220, LoadCfgF32(cfg, 1408 + 220) * (perf ? 0.45f : 0.70f));
  if (perf) {
    const float rm_start = LoadCfgF32(cfg, 1408 + 224);
    if (rm_start > 6.0f)
      StoreCfgF32(cfg, 1408 + 224, 6.0f);   // RoadMarkingsFadeStartDistance
    const float rm_end = LoadCfgF32(cfg, 1408 + 228);
    if (rm_end > 12.0f)
      StoreCfgF32(cfg, 1408 + 228, 12.0f);  // RoadMarkingsFadeEndDistance
  }

  // LodDithering (+1680): disable dual-LOD alpha-discard transitions
  if (vt_dith == kVtLodDithering) {
    StoreCfgI32(cfg, 1680 + 12, 1);  // DisableLODDithering
  }

  // Shadows (+1744)
  StoreCfgI32(cfg, 1744 + 20, 1);  // DisableShadowGenTerrain
  const i32 target_casc = perf ? 2 : 3;
  const i32 new_casc = (o_casc > target_casc) ? target_casc : o_casc;
  if (new_casc != o_casc)
    StoreCfgI32(cfg, 1744 + 52, new_casc);  // CascadesNum (2 => 2x1 atlas, cuts 2 cascade passes)
  i32 new_sh_sz = o_sh_sz, new_csm_sz = o_csm_sz, new_fsm_sz = o_fsm_sz;
  if (allow_tex_size) {
    const i32 target_sh = perf ? 384 : 512;
    const i32 target_csm = perf ? 448 : 512;
    const i32 target_fsm = perf ? 512 : 768;
    const i32 target_gr = 256;
    const i32 target_stat = perf ? 128 : 192;
    if (o_sh_sz > target_sh) {
      new_sh_sz = target_sh;
      StoreCfgI32(cfg, 1744 + 280, new_sh_sz);  // ShadowMapSize
    }
    if (o_csm_sz > target_csm) {
      new_csm_sz = target_csm;
      StoreCfgI32(cfg, 1744 + 284, new_csm_sz);  // CSMShadowMapSize
    }
    if (o_fsm_sz > target_fsm) {
      new_fsm_sz = target_fsm;
      StoreCfgI32(cfg, 1744 + 408, new_fsm_sz);  // FSMShadowMapSize
    }
    if (LoadCfgI32(cfg, 1744 + 292) > target_gr)
      StoreCfgI32(cfg, 1744 + 292, target_gr);   // GodRaysShadowMapSize
    if (LoadCfgI32(cfg, 1744 + 372) > target_stat)
      StoreCfgI32(cfg, 1744 + 372, target_stat); // StaticShadowMapSize
  }
  StoreCfgI32(cfg, 1744 + 296, 0);  // SoftShadows
  StoreCfgF32(cfg, 1744 + 320, std::max(LoadCfgF32(cfg, 1744 + 320), perf ? 0.08f : 0.06f));  // MinProjectedRatio
  StoreCfgI32(cfg, 1744 + 324, 1);  // ForceLeafSingleSlice
  StoreCfgI32(cfg, 1744 + 376, 0);  // AlwaysUpdateNewStaticShadowMaps
  StoreCfgI32(cfg, 1744 + 380, 0);  // ShadowBilateralBlur
  StoreCfgI32(cfg, 1744 + 384, std::min(LoadCfgI32(cfg, 1744 + 384), 3));  // ShadowBilateralBlurNumSamples
  StoreCfgF32(cfg, 1744 + 304, LoadCfgF32(cfg, 1744 + 304) * (perf ? 0.35f : 0.60f));
  float n_sun[4];
  if (new_casc == 2) {
    n_sun[0] = 10.0f;
    n_sun[1] = 55.0f;
    n_sun[2] = 55.0f;
    n_sun[3] = 55.0f;
  } else {
    const float sun_mul = perf ? 0.70f : 0.82f;
    n_sun[0] = o_sun0 * sun_mul;
    n_sun[1] = o_sun1 * sun_mul;
    n_sun[2] = o_sun2 * sun_mul;
    n_sun[3] = o_sun3 * sun_mul;
  }
  const float obj_csm_floor[4] = {perf ? 0.35f : 0.20f, perf ? 1.0f : 0.60f, perf ? 2.5f : 1.5f, perf ? 4.0f : 2.5f};
  const float tree_csm_floor[4] = {perf ? 0.50f : 0.30f, perf ? 1.5f : 0.90f, perf ? 3.0f : 2.0f, perf ? 5.0f : 3.5f};
  const float csm_min_mul = perf ? 1.6f : 1.3f;
  for (u32 i = 0; i < 4; ++i) {
    StoreCfgF32(cfg, 1744 + 56 + i * 4, n_sun[i]);
    StoreCfgF32(cfg, 1744 + 104 + i * 4, std::max(LoadCfgF32(cfg, 1744 + 104 + i * 4) * csm_min_mul, obj_csm_floor[i]));
    StoreCfgF32(cfg, 1744 + 120 + i * 4, std::max(LoadCfgF32(cfg, 1744 + 120 + i * 4) * csm_min_mul, tree_csm_floor[i]));
  }
  if (perf && !spots_cast_shadows)
    StoreCfgI32(cfg, 1744 + 332, 0);  // SpotsCastShadows (preserves 100% of deferred spotlight lighting)
  StoreCfgI32(cfg, 1744 + 368, std::min(LoadCfgI32(cfg, 1744 + 368), perf ? 1 : 4));  // MaxStaticShadowMaps
  StoreCfgF32(cfg, 1744 + 400, std::max(LoadCfgF32(cfg, 1744 + 400) * (perf ? 3.5f : 1.5f), perf ? 0.40f : 0.08f));
  StoreCfgF32(cfg, 1744 + 420, LoadCfgF32(cfg, 1744 + 420) * (perf ? 0.50f : 0.75f));
  StoreCfgI32(cfg, 1744 + 440, perf ? 1 : 0);  // LRShadowDisable
  StoreCfgF32(cfg, 1744 + 492, LoadCfgF32(cfg, 1744 + 492) * (perf ? 0.55f : 0.75f));

  // Road (+2272)
  if (vt_road == kVtRoad && perf) {
    StoreCfgF32(cfg, 2272 + 36, std::min(LoadCfgF32(cfg, 2272 + 36), 52.0f));  // RoadLowResDistance
    StoreCfgI32(cfg, 2272 + 40, std::min(LoadCfgI32(cfg, 2272 + 40), 8));      // RoadMaxNbrBuildJobsPerFrame
  }

  // Particles (+2388)
  if (vt_part == kVtParticles) {
    StoreCfgI32(cfg, 2388 + 12, std::min(LoadCfgI32(cfg, 2388 + 12), perf ? 8 : 16));  // AmbianceParticlesMaxStarted
  }

  // DeferredFX (+2448): disable expensive multi-tap NPC skin SSS & hair filter passes
  if (vt_dfx == kVtDeferredFX) {
    StoreCfgI32(cfg, 2448 + 24, 0);  // SkinSSSSamples
    StoreCfgI32(cfg, 2448 + 72, 0);  // HairFilterSamples
  }

  out_lod_scale = new_lod;
  RGPU_INFO("[renut] WatchDogs CRenderConfig {} ({:#010x}) preset={} texSz={}: "
            "UseSSAO {}->0 FogHalfRes {}->1 DOF {}->0 MB {}->0 FXAA {}->{} ParaDis={} | "
            "LodScale {:.2f}->{:.2f} KillLodScale {:.2f}->{:.2f} RealTreesLodScale {:.2f}->{:.2f} "
            "LeavesRatio {:.2f}->{:.2f} SceneObjMin {:.3f}->{:.3f} BldgSwitch {:.1f}->{:.1f} "
            "BldgKill {:.1f}->{:.1f} BldgWorldKill {:.1f}->{:.1f} | "
            "Cascades {}->{} ShMap {}->{} CSM {}->{} FSM {}->{} SoftShadows {}->0 ShBlur {}->0 LRShadowDisable {}->{} "
            "SunRange ({:.1f},{:.1f},{:.1f},{:.1f})->({:.1f},{:.1f},{:.1f},{:.1f}) | "
            "DepthMode {}->{} DepthPass={} DepthAlpha {}->0 SpotsSh {}->{} NoLodDither={} NoVegDisp={} NoSSS/Hair={}",
            tag, va, perf ? "performance" : "balanced", allow_tex_size ? 1 : 0,
            o_ssao, o_fog_hr, o_dof, o_mb, o_fxaa, perf ? 0 : 1, disable_paraboloid ? 1 : 0,
            o_lod, new_lod, o_kill, new_kill, o_trees, new_trees, o_leaves, new_leaves,
            o_scene_min, new_scene_min, o_bld_sw, new_bld_sw,
            o_bld_kill, new_bld_kill, o_bld_world_kill, new_bld_world_kill,
            o_casc, new_casc, o_sh_sz, new_sh_sz, o_csm_sz, new_csm_sz, o_fsm_sz, new_fsm_sz,
            o_soft, o_sh_blur, o_lr_dis, perf ? 1 : 0,
            o_sun0, o_sun1, o_sun2, o_sun3,
            n_sun[0], n_sun[1], n_sun[2], n_sun[3],
            o_depth_mode, new_depth_mode, o_depth_pass, o_depth_alpha,
            o_spots_sh, (perf && !spots_cast_shadows) ? 0 : o_spots_sh,
            vt_dith == kVtLodDithering ? 1 : 0,
            vt_veg == kVtVegetation ? 1 : 0, vt_dfx == kVtDeferredFX ? 1 : 0);
  return true;
}

void PatchWatchdogsTrafficConfig(uint8_t *base, u32 cfg_va, const char *tag) {
  const int8_t mode = WatchdogsPerfPresetMode();
  if (mode == 0 || !WatchdogsTrimFarTraffic() || !IsValidGuestPtrVa(cfg_va))
    return;
  std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
  if (g_wd_patched_traffic_cfg == cfg_va)
    return;
  u8 *cfg = base + cfg_va;
  if (u32(LoadCfgI32(cfg, 0)) != kVtTrafficConfig)
    return;
  const bool perf = (mode == 2);

  // Base pools only (+388 Vehicles, +444 Civilians); mission/script override pools (+724) stay untouched.
  u8 *veh_pool = cfg + 388u;
  u8 *civ_pool = cfg + 444u;
  const i32 o_veh_max = LoadCfgI32(veh_pool, 0);
  const i32 o_veh_var = LoadCfgI32(veh_pool, 8);
  const i32 o_civ_max = LoadCfgI32(civ_pool, 0);
  const i32 o_civ_var = LoadCfgI32(civ_pool, 8);
  const float o_veh_mod_out = LoadCfgF32(veh_pool, 32);
  const float o_civ_mod_out = LoadCfgF32(civ_pool, 32);

  auto scale_pool = [&](u8 *pool, i32 min_res) {
    const i32 max_r = LoadCfgI32(pool, 0);
    if (max_r > min_res)
      StoreCfgI32(pool, 0, std::max(min_res, i32(max_r * (perf ? 0.48f : 0.80f))));
    const i32 max_v = LoadCfgI32(pool, 8);
    if (max_v > 4)
      StoreCfgI32(pool, 8, std::max(4, i32(max_v * (perf ? 0.60f : 0.85f))));
    const float mod_out = LoadCfgF32(pool, 32);
    if (mod_out > 0.0f && std::isfinite(mod_out))
      StoreCfgF32(pool, 32, mod_out * (perf ? 0.35f : 0.75f));
    const float rad_out = LoadCfgF32(pool, 40);
    if (rad_out > 0.0f && std::isfinite(rad_out))
      StoreCfgF32(pool, 40, rad_out * (perf ? 0.55f : 0.82f));
  };
  scale_pool(veh_pool, 10);
  scale_pool(civ_pool, 9);
  scale_pool(cfg + 612u, 2);  // Boats pool

  if (perf) {
    const float d_max = LoadCfgF32(cfg, 340u);
    if (d_max > 0.72f && d_max <= 2.5f && std::isfinite(d_max))
      StoreCfgF32(cfg, 340u, 0.72f);  // VehicleDensitySelectorMaxValue
    const float p_ratio = LoadCfgF32(cfg, 360u);
    if (p_ratio > 0.1f && p_ratio <= 2.0f && std::isfinite(p_ratio))
      StoreCfgF32(cfg, 360u, p_ratio * 0.55f);  // ParkedCarsRatio
    const float e_ratio = LoadCfgF32(cfg, 372u);
    if (e_ratio > 0.1f && e_ratio <= 2.0f && std::isfinite(e_ratio))
      StoreCfgF32(cfg, 372u, e_ratio * 0.55f);  // EnticersRatio
  }

  // Base sources only (*(cfg+1072)); mission/script override sources (*(cfg+9888)) stay untouched.
  const u32 src_buf_va = LoadCfgU32(cfg, 1072u);
  const u16 src_cnt = LoadCfgU16(cfg, 1076u);
  i32 o_tr_f = 0, o_tr_b = 0, o_tr_un = 0, o_tr_fu = 0;
  i32 n_tr_f = 0, n_tr_b = 0, n_tr_un = 0, n_tr_fu = 0;
  float o_ped_blob = 0.0f, n_ped_blob = 0.0f;
  if (IsValidGuestPtrVa(src_buf_va) && src_cnt > 0 && src_cnt <= 16u) {
    for (u16 idx : {u16(0), u16(1), u16(2), u16(3), u16(4), u16(5), u16(10), u16(11)}) {
      if (idx >= src_cnt)
        continue;
      u8 *src = base + src_buf_va + u32(idx) * 628u;
      const float safe_r = LoadCfgF32(src, 12u);  // SafeSphere.Radius (never modified)
      const float safe_floor = (safe_r > 0.0f && std::isfinite(safe_r)) ? (safe_r + 10.0f) : 10.0f;
      auto scale_sphere = [&](u32 base_off, float mul) {
        const float r = LoadCfgF32(src, base_off + 4u);
        if (r > safe_floor && std::isfinite(r))
          StoreCfgF32(src, base_off + 4u, std::max(safe_floor, r * mul));
        const float ex = LoadCfgF32(src, base_off + 12u);
        if (ex > 0.0f && std::isfinite(ex))
          StoreCfgF32(src, base_off + 12u, ex * mul);
        const float rmax = LoadCfgF32(src, base_off + 28u);
        if (rmax > safe_floor && std::isfinite(rmax))
          StoreCfgF32(src, base_off + 28u, std::max(safe_floor, rmax * mul));
      };
      scale_sphere(20u, perf ? 0.62f : 0.85f);   // FirstSphere
      scale_sphere(104u, perf ? 0.58f : 0.82f);  // SecondSphere
      scale_sphere(164u, perf ? 0.54f : 0.80f);  // ThirdSphere

      if (u32(LoadCfgI32(src, 236u)) == kVtLaneBrowser) {
        if (idx == 0) {
          o_tr_f = LoadCfgI32(src, 240u);
          o_tr_b = LoadCfgI32(src, 248u);
          o_tr_un = LoadCfgI32(src, 456u);
          o_tr_fu = LoadCfgI32(src, 464u);
        }
        auto scale_i32 = [&](u32 off, float mul, i32 floor_v) {
          const i32 cur = LoadCfgI32(src, off);
          if (cur > floor_v)
            StoreCfgI32(src, off, std::max(floor_v, i32(cur * mul)));
        };
        scale_i32(240u, perf ? 0.62f : 0.85f, 42);  // DistanceFront
        scale_i32(248u, perf ? 0.42f : 0.75f, 24);  // DistanceBack
        scale_i32(256u, perf ? 0.65f : 0.85f, 58);  // distFront_at_max_speed
        scale_i32(272u, perf ? 0.42f : 0.75f, 28);  // distBack_at_max_speed
        scale_i32(456u, perf ? 0.55f : 0.82f, 48);  // UnspawnRadius
        scale_i32(464u, perf ? 0.48f : 0.80f, 78);  // ForcedUnspawnDistance
        if (idx == 0) {
          n_tr_f = LoadCfgI32(src, 240u);
          n_tr_b = LoadCfgI32(src, 248u);
          n_tr_un = LoadCfgI32(src, 456u);
          n_tr_fu = LoadCfgI32(src, 464u);
        }
      }
      if (u32(LoadCfgI32(src, 472u)) == kVtSpawnBlob) {
        const float blob_r = LoadCfgF32(src, 476u);
        if (idx == 1) o_ped_blob = blob_r;
        const float blob_floor = (safe_r > 0.0f && std::isfinite(safe_r)) ? (safe_r + 8.0f) : 8.0f;
        if (blob_r > blob_floor && std::isfinite(blob_r))
          StoreCfgF32(src, 476u, std::max(blob_floor, blob_r * (perf ? 0.60f : 0.85f)));
        if (idx == 1) n_ped_blob = LoadCfgF32(src, 476u);
        const float side_r = LoadCfgF32(src, 532u);
        if (side_r > 0.0f && std::isfinite(side_r))
          StoreCfgF32(src, 532u, side_r * (perf ? 0.50f : 0.80f));  // SideSectorWantedRatio
        const float back_r = LoadCfgF32(src, 540u);
        if (back_r > 0.0f && std::isfinite(back_r))
          StoreCfgF32(src, 540u, back_r * (perf ? 0.25f : 0.65f));  // BackSectorWantedRatio
      }
      const float fov_un = LoadCfgF32(src, 620u);
      if (fov_un > safe_floor && std::isfinite(fov_un))
        StoreCfgF32(src, 620u, std::max(safe_floor, fov_un * (perf ? 0.60f : 0.85f)));  // MinUnspawnRadiusFOV
    }
  }
  g_wd_patched_traffic_cfg = cfg_va;
  RGPU_INFO("[renut] WatchDogs CTrafficConfig {} ({:#010x}) preset={}: "
            "VehPool max {}->{} var {}->{} outerMod {:.2f}->{:.2f} | "
            "CivPool max {}->{} var {}->{} outerMod {:.2f}->{:.2f} | "
            "Traffic front/back/unspawn/forced {}/{}/{}/{}->{}/{}/{}/{} | PedBlob {:.1f}->{:.1f}",
            tag, cfg_va, perf ? "performance" : "balanced",
            o_veh_max, LoadCfgI32(veh_pool, 0), o_veh_var, LoadCfgI32(veh_pool, 8), o_veh_mod_out, LoadCfgF32(veh_pool, 32),
            o_civ_max, LoadCfgI32(civ_pool, 0), o_civ_var, LoadCfgI32(civ_pool, 8), o_civ_mod_out, LoadCfgF32(civ_pool, 32),
            o_tr_f, o_tr_b, o_tr_un, o_tr_fu, n_tr_f, n_tr_b, n_tr_un, n_tr_fu, o_ped_blob, n_ped_blob);
}

void PatchWatchdogsCivilianOpt(uint8_t *base, u32 opt_va, const char *tag) {
  const int8_t mode = WatchdogsPerfPresetMode();
  if (mode == 0 || !WatchdogsTrimFarTraffic() || !IsValidGuestPtrVa(opt_va))
    return;
  std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
  if (g_wd_patched_civ_opt == opt_va)
    return;
  u8 *opt = base + opt_va;
  if (u32(LoadCfgI32(opt, 0)) != kVtCivilianOptSettings)
    return;
  const bool perf = (mode == 2);
  const float o_smin = LoadCfgF32(opt, 24u);
  const float o_smax = LoadCfgF32(opt, 32u);
  const float o_cloth = LoadCfgF32(opt, 40u);
  const i32 o_cmod = LoadCfgI32(opt, 48u);

  if (o_smin > 0.5f && std::isfinite(o_smin))
    StoreCfgF32(opt, 24u, std::min(o_smin, perf ? 8.0f : 14.0f));   // fSlicingMinDistance
  if (o_smax > 5.0f && std::isfinite(o_smax))
    StoreCfgF32(opt, 32u, std::min(o_smax, perf ? 20.0f : 36.0f));  // fSlicingMaxDistance
  if (o_cloth >= 0.0f && std::isfinite(o_cloth))
    StoreCfgF32(opt, 40u, std::max(o_cloth, perf ? 0.45f : 0.30f));  // ClothSizeLimitOnScreen
  if (o_cmod > 0)
    StoreCfgI32(opt, 48u, std::max(o_cmod, perf ? 8 : 6));  // ClothMaxModulo

  for (u32 idx : {1u, 2u, 6u, 7u}) {  // RaycastNavmesh, ComputeAvoidanceCone, Animation, FakeCrowd
    u8 *e = opt + 56u + idx * 40u;
    const float dmin = LoadCfgF32(e, 0u);
    const float dmax = LoadCfgF32(e, 8u);
    if (dmin > 1.0f && std::isfinite(dmin))
      StoreCfgF32(e, 0u, dmin * (perf ? 0.60f : 0.80f));
    if (dmax > 1.0f && std::isfinite(dmax))
      StoreCfgF32(e, 8u, dmax * (perf ? 0.60f : 0.80f));
    const i32 mmod = LoadCfgI32(e, 32u);
    if (mmod > 0)
      StoreCfgI32(e, 32u, std::min(16, mmod + (perf ? 2 : 1)));
  }
  for (u32 idx : {0u, 4u, 5u}) {  // ControllerUpdate, UpdateThreatProximity, StateManager
    u8 *e = opt + 56u + idx * 40u;
    const float dmin = LoadCfgF32(e, 0u);
    const float dmax = LoadCfgF32(e, 8u);
    if (dmin > 1.0f && std::isfinite(dmin))
      StoreCfgF32(e, 0u, dmin * (perf ? 0.72f : 0.85f));
    if (dmax > 1.0f && std::isfinite(dmax))
      StoreCfgF32(e, 8u, dmax * (perf ? 0.65f : 0.82f));
    const i32 mmod = LoadCfgI32(e, 32u);
    if (mmod > 0)
      StoreCfgI32(e, 32u, std::min(8, mmod + (perf ? 2 : 1)));
  }
  g_wd_patched_civ_opt = opt_va;
  RGPU_INFO("[renut] WatchDogs CCivilianOptimizationSettings {} ({:#010x}): "
            "SliceDist ({:.1f},{:.1f})->({:.1f},{:.1f}) ClothSize {:.2f}->{:.2f} ClothMod {}->{}",
            tag, opt_va, o_smin, o_smax, LoadCfgF32(opt, 24u), LoadCfgF32(opt, 32u),
            o_cloth, LoadCfgF32(opt, 40u), o_cmod, LoadCfgI32(opt, 48u));
}

void PatchWatchdogsFakeTrafficSettings(uint8_t *base, u32 mgr_va, const char *tag) {
  const int8_t mode = WatchdogsPerfPresetMode();
  if (mode == 0 || !WatchdogsTrimFarTraffic() || !IsValidGuestPtrVa(mgr_va))
    return;
  const u32 settings_va = LoadGuestU32(mgr_va + 1456u);
  if (!IsValidGuestPtrVa(settings_va))
    return;
  std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
  if (g_wd_patched_fake_traffic == settings_va)
    return;
  u8 *s = base + settings_va;
  if (u32(LoadCfgI32(s, 0)) != kVtFakeTrafficGlobalSettings)
    return;
  const bool perf = (mode == 2);
  const float o_in = LoadCfgF32(s, 56u);
  const float o_out = LoadCfgF32(s, 60u);
  const float o_fov = LoadCfgF32(s, 76u);
  float n_out = o_out, n_fov = o_fov;
  if (perf) {
    if (o_out > o_in + 40.0f && std::isfinite(o_in) && std::isfinite(o_out)) {
      n_out = std::max(o_in + 40.0f, std::min(o_out, 360.0f));
      StoreCfgF32(s, 60u, n_out);  // CurrentGen.fFadeOutDistance
    }
    if (o_fov > 240.0f && std::isfinite(o_fov)) {
      n_fov = std::min(o_fov, 240.0f);
      StoreCfgF32(s, 76u, n_fov);  // CurrentGen.fFadeFovDistance
    }
  }
  g_wd_patched_fake_traffic = settings_va;
  RGPU_INFO("[renut] WatchDogs CFakeTrafficGlobalSettings {} ({:#010x}) preset={}: "
            "FadeIn {:.1f} FadeOut {:.1f}->{:.1f} FadeFov {:.1f}->{:.1f}",
            tag, settings_va, perf ? "performance" : "balanced",
            o_in, o_out, n_out, o_fov, n_fov);
}

void OnWatchdogsConfigLoaded(uint8_t *base, u32 cfg_va, const char *reason) {
  const int8_t mode = WatchdogsPerfPresetMode();
  if (mode == 0 || !IsValidGuestPtrVa(cfg_va))
    return;
  u8 *cfg = base + cfg_va;
  const u32 vt = u32(LoadCfgI32(cfg, 0));
  const bool perf = (mode == 2);
  if (vt == kVtEngineConfig) {
    std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
    if (PatchWatchdogsEngineConfig(cfg, cfg_va, reason, perf))
      g_wd_patched_engine_cfg = cfg_va;
    return;
  }
  if (vt == kVtRealtreeConfig) {
    std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
    if (PatchWatchdogsRealtreeConfig(cfg, cfg_va, reason, perf))
      g_wd_patched_realtree_cfg = cfg_va;
    return;
  }
  if (vt == kVtEngineServicesConfig) {
    std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
    if (PatchWatchdogsEngineServicesConfig(cfg, cfg_va, reason, perf))
      g_wd_patched_services_cfg = cfg_va;
    return;
  }
  if (vt != kVtRenderConfig)
    return;
  std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
  const bool disable_paraboloid = WatchdogsDisableParaboloid();
  const bool disable_depth_prepass = WatchdogsDisableDepthPrepass();
  const bool spots_cast_shadows = WatchdogsSpotsCastShadows();
  // Lock target shadow/reflection sizes synchronously on CConfig::Load and re-stamp identical sizes on CConfig::Reload.
  if (IsWatchdogsRenderConfigPatched(cfg, perf, disable_paraboloid, disable_depth_prepass, spots_cast_shadows,
                                     g_wd_expected_lod_scale)) {
    g_wd_patched_cfg = cfg_va;
  } else if (PatchOneWatchdogsRenderConfig(cfg, cfg_va, reason, perf, disable_paraboloid, true, g_wd_expected_lod_scale)) {
    g_wd_patched_cfg = cfg_va;
    g_wd_sizes_locked = true;
  }
  const u32 rend_va = LoadGuestU32(kGuestRendererGlobalVa);
  if (IsValidGuestPtrVa(rend_va)) {
    u8 *rend_ptr = base + rend_va;
    if (u32(LoadCfgI32(rend_ptr, 0)) == kVtRenderer) {
      const u32 copy_va = u32(LoadCfgI32(rend_ptr, 20));
      if (IsValidGuestPtrVa(copy_va) && copy_va != cfg_va) {
        u8 *copy_ptr = base + copy_va;
        // Wave 31: guard against double-scaling CRenderer::config when CConfig::Reload only reset global.
        if (IsWatchdogsRenderConfigPatched(copy_ptr, perf, disable_paraboloid, disable_depth_prepass,
                                           spots_cast_shadows, g_wd_expected_lod_scale)) {
          g_wd_patched_copy = copy_va;
        } else {
          float ignored = 0.0f;
          if (PatchOneWatchdogsRenderConfig(copy_ptr, copy_va, "CRenderer::config(sync)", perf,
                                            disable_paraboloid, true, ignored)) {
            g_wd_patched_copy = copy_va;
          }
        }
      }
    }
  }
}

void TryApplyWatchdogsRenderConfigPreset() {
  const int8_t mode = WatchdogsPerfPresetMode();
  if (mode == 0)
    return;
  std::lock_guard<std::mutex> lock(g_wd_preset_mutex);
  const bool perf = (mode == 2);
  const bool disable_paraboloid = WatchdogsDisableParaboloid();
  const bool disable_depth_prepass = WatchdogsDisableDepthPrepass();
  const bool spots_cast_shadows = WatchdogsSpotsCastShadows();

  static u32 verify_tick = 0;

  const u32 cfg_va = LoadGuestU32(kGuestRenderConfigGlobalVa);
  const u32 rend_va = LoadGuestU32(kGuestRendererGlobalVa);
  u32 copy_va = 0;
  if (IsValidGuestPtrVa(rend_va)) {
    if (u8 *rend_ptr = GuestPtr<u8>(rend_va); rend_ptr && u32(LoadCfgI32(rend_ptr, 0)) == kVtRenderer) {
      const u32 cand = u32(LoadCfgI32(rend_ptr, 20));
      if (IsValidGuestPtrVa(cand))
        copy_va = cand;
    }
  }

  // Periodically verify CRenderConfig / CEngineConfig / CRealtreeConfig weren't reset by UpdateCurrentQuality/reload.
  bool force_recheck = false;
  if ((++verify_tick % 60u) == 0u) {
    if (g_wd_patched_copy != 0 && copy_va == g_wd_patched_copy && g_wd_expected_lod_scale > 0.0f) {
      if (u8 *copy_ptr = GuestPtr<u8>(copy_va)) {
        if (u32(LoadCfgI32(copy_ptr, 0)) == kVtRenderConfig &&
            !IsWatchdogsRenderConfigPatched(copy_ptr, perf, disable_paraboloid, disable_depth_prepass,
                                            spots_cast_shadows, g_wd_expected_lod_scale)) {
          g_wd_patched_cfg = 0;
          g_wd_patched_copy = 0;
          force_recheck = true;
        }
      }
    }
    const u32 eng_va = LoadGuestU32(kGuestEngineConfigGlobalVa);
    if (IsValidGuestPtrVa(eng_va)) {
      if (u8 *eng_ptr = GuestPtr<u8>(eng_va); PatchWatchdogsEngineConfig(eng_ptr, eng_va, "global(check)", perf))
        g_wd_patched_engine_cfg = eng_va;
    }
    const u32 rt_va = LoadGuestU32(kGuestRealtreeConfigGlobalVa);
    if (rt_va != g_wd_patched_realtree_cfg && IsValidGuestPtrVa(rt_va)) {
      if (u8 *rt_ptr = GuestPtr<u8>(rt_va); PatchWatchdogsRealtreeConfig(rt_ptr, rt_va, "global", perf))
        g_wd_patched_realtree_cfg = rt_va;
    }
  }

  if (!force_recheck && (!cfg_va || cfg_va == g_wd_patched_cfg) && (!copy_va || copy_va == g_wd_patched_copy)) [[likely]]
    return;

  const bool allow_sz = g_wd_sizes_locked || (g_wd_patched_copy == 0 && copy_va == 0);
  if (cfg_va != g_wd_patched_cfg && IsValidGuestPtrVa(cfg_va)) {
    u8 *cfg_ptr = GuestPtr<u8>(cfg_va);
    if (IsWatchdogsRenderConfigPatched(cfg_ptr, perf, disable_paraboloid, disable_depth_prepass,
                                       spots_cast_shadows, g_wd_expected_lod_scale)) {
      g_wd_patched_cfg = cfg_va;
    } else if (PatchOneWatchdogsRenderConfig(cfg_ptr, cfg_va, "global", perf, disable_paraboloid, allow_sz,
                                             g_wd_expected_lod_scale)) {
      g_wd_patched_cfg = cfg_va;
      if (allow_sz)
        g_wd_sizes_locked = true;
    }
  }
  if (copy_va != g_wd_patched_copy && copy_va) {
    if (copy_va == cfg_va) {
      g_wd_patched_copy = copy_va;
    } else if (u8 *copy_ptr = GuestPtr<u8>(copy_va)) {
      const bool already_scaled =
          g_wd_patched_cfg != 0 &&
          IsWatchdogsRenderConfigPatched(copy_ptr, perf, disable_paraboloid, disable_depth_prepass,
                                         spots_cast_shadows, g_wd_expected_lod_scale);
      if (already_scaled) {
        g_wd_patched_copy = copy_va;
        RGPU_INFO("[renut] WatchDogs CRenderConfig CRenderer::config ({:#010x}) already carries preset (LodScale={:.2f})",
                  copy_va, g_wd_expected_lod_scale);
      } else {
        float ignored = 0.0f;
        if (PatchOneWatchdogsRenderConfig(copy_ptr, copy_va, "CRenderer::config", perf, disable_paraboloid,
                                          g_wd_sizes_locked, ignored)) {
          g_wd_patched_copy = copy_va;
        }
      }
    }
  }
}

// The newest fence queued for completion (the title device's).
std::atomic<u32> g_queued_fence{0};

// What CDevice::SetFence (0x82246420) does at a KickOff: the current fence
// covers the work issued so far, and the device moves on to the next. The
// fence completes when the render thread has read that work's data (and
// written its memexport results): until then the game must not reuse it.
// Without completing no resource tagged with a fence would stop being busy.
void KickFence(u8 *bytes) {
  const u32 fence = *reinterpret_cast<const be_u32 *>(bytes + d3d::kDeviceOffsetFenceTag);
  const u32 completion = *reinterpret_cast<const be_u32 *>(bytes + kDeviceOffsetFenceCompletion);
  WriteU32(bytes, d3d::kDeviceOffsetFenceTag, fence + 2);
  g_queued_fence.store(fence, std::memory_order_release);
  render_thread::QueueFenceCompletion(completion, fence, LastCallback());
}

// IsFencePending's test.
bool FencePending(const u8 *bytes, u32 fence) {
  const u32 tag = *reinterpret_cast<const be_u32 *>(bytes + d3d::kDeviceOffsetFenceTag);
  const u32 completion = *reinterpret_cast<const be_u32 *>(bytes + kDeviceOffsetFenceCompletion);
  const auto *word = GuestPtr<const be_u32>(completion);
  return word && tag - fence < tag - u32(*word);
}

// ---------------------------------------------------------------------------
// Device initialisation (N&B's D3D, natively)
// ---------------------------------------------------------------------------

// D3D::XenonGpu_Initialize: the register image's power-on values, everything
// dirty. (Its register writes go into the ring.)
void XenonGpuInitialize(native::Device d) {
  d.SetQ(0x2FA8, 0x00000000FFFFFFFFull);
  for (u32 i = 0; i < 26; ++i)  // texture fetch constants: type 0
    d.SetW(native::off::TextureFetch + i * 24, d.W(native::off::TextureFetch + i * 24) & ~3u);
  for (u32 i = 0; i < 18; ++i) {  // vertex fetch constants: type 1
    const u32 offset = native::off::VertexFetch + i * 8;
    d.SetW(offset, (d.W(offset) & ~3u) | 1);
  }
  d.SetW(0x28BC, 0x20002000);
  d.SetW(0x29D4, 0xFF000);
  d.SetW(0x2A14, 0x10);
  d.SetW(native::off::ClipControl, d.W(native::off::ClipControl) | 0x80000);
  d.SetW(0x2984, 0xE);
  d.SetW(0x2A10, 0xE);
  d.SetW(0x296C, 8);
  d.SetW(0x29D8, 0xFF100);
  d.SetW(0x2954, 4);
  // PA_SU_SC_MODE_CNTL vtx_window_offset_enable: one-tile draws are in screen
  // space (see draw.cpp, ComputeViewport).
  d.SetW(native::off::ModeControl, d.W(native::off::ModeControl) | 0x10000);
  d.SetW(0x28CC, 0xFFFFFF);
  d.SetW(0x29C0, 4);
  d.SetW(0x2A48, 2);
  for (u32 word = 0; word < 5; ++word)
    d.SetPending(word, ~u64(0));
  d.SetW(0x2AA4, 0xE);
}

// D3D::InitializeApiState (0x82641BC8).
void InitializeApiState(native::Device d) {
  const u32 present_interval = d.W(0x36B0);
  const u32 behavior_flags2 = d.W(d3d::kDeviceOffsetBehaviorFlags);
  native::InitializeStateTables(d);
  d.SetW(0x3118, 5);
  d.SetW(0x311C, 1);
  native::SetScreenExtentQueryMode(d, 2);  // D3DSEQM_PRECLIP
  d.SetW(0x3208, 2);
  d.SetW(0x3150, 0x2A23B9);
  d.SetH(0x314C, 0);
  d.SetH(0x314E, 0);
  d.SetB(0x3154, 0);
  d.SetB(0x3155, 0);
  d.SetB(0x3156, 0);
  d.SetW(0x315C, ~0u);
  d.SetW(0x3160, 0);
  d.SetW(0x3158, 0x00FF0000);
  d.SetW(0x3130, 1);
  d.SetW(0x3134, 0);
  d.SetW(0x3148, 0);
  d.SetW(d3d::kDeviceOffsetVertexDeclaration, d.va + 0x3118);
  d.Dirty(2, 0x80000);
  d.SetW(0x36B0, present_interval);
  const u32 flags2 = d.W(d3d::kDeviceOffsetBehaviorFlags);
  d.SetW(d3d::kDeviceOffsetBehaviorFlags, (behavior_flags2 & 1) ? (flags2 | 1) : (flags2 & ~1u));
  d.SetW(native::off::PredicationSet, 0);
  native::UpdateTilePredicated(d);
  d.SetW(native::off::Predication, ~0u);
  d.SetW(native::off::RunPredicationState, 0);
  d.SetW(native::off::TilePredication, 0);
  d.SetW(native::off::RunPredication, 0);
  if (!(d.B(native::off::Flags) & native::kFlagsNoHardware))
    native::SetShaderGPRAllocation(d, 0, 0, 0);
}

// sub_82644AC8: the scaler parameters (D3DPRESENT_PARAMETERS +0x60) the
// device keeps. N&B's code then derives the default scaling for the video
// mode and passes it to VdCallGraphicsNotificationRoutines: the display's.
void SetScalerParameters(native::Device d, const be_u32 *scaler) {
  u32 copy[14] = {};
  for (u32 i = 0; i < 6; ++i)
    copy[i] = scaler[i];
  copy[6] = copy[10] = scaler[6] ? 3 : 0;
  for (u32 i = 0; i < 14; ++i)
    d.SetW(kDeviceOffsetScalerParameters + i * 4, copy[i]);  // katamari-nx: 0x359C->0x3584
  d.SetB(native::off::Flags2, d.B(native::off::Flags2) | 0x10);
}

void SetGammaRamp(native::Device d, const u16 *ramp);
void SetPWLGamma(native::Device d, const u16 *pwl);

// BOOL D3D::InitializePresentationParameters(CDevice*, D3DPRESENT_PARAMETERS*)
// [0x82641EA8]: the video mode, the automatic back/depth buffers and the
// presentation state. N&B's parameters (sub_823BB980) disable the automatic
// front buffer and depth buffer and ask for the back buffer.
bool InitializePresentationParameters(native::Device d, u32 parameters_va) {
  const auto *p = GuestPtr<const be_u32>(parameters_va);
  if (!p)
    return false;
  const u32 width = p[0];
  const u32 height = p[1];
  const u32 back_format = p[2];
  const u32 multisample = p[4];
  const u32 depth_format = p[10];
  u32 front_format = p[16];
  // The front buffer format, as the scanout reads it.
  if (front_format == 0 || front_format == 0x28280186u)
    front_format = 0x28280106u;
  else if (front_format == 0x18280186u)
    front_format = 0x18280106u;
  else if (front_format == 0x282801B6u)
    front_format = 0x28280136u;
  else if (front_format == 0x182801B6u)
    front_format = 0x18280136u;

  rex::system::X_VIDEO_MODE mode{};
  rex::kernel::xboxkrnl::VdQueryVideoMode(&mode);
  d.SetW(0x55C0, u32(mode.display_width));
  d.SetW(0x55C8, u32(mode.display_width));
  d.SetW(0x55CC, u32(i64(float(mode.refresh_rate) + 0.5f)));
  d.SetW(0x55C4, u32(mode.display_height));

  if (!p[15])  // DisableAutoFrontBuffer
    RGPU_ERROR("InitializePresentationParameters: an automatic front buffer is not supported");
  if (!p[14]) {  // DisableAutoBackBuffer
    const u32 surface = native::CreateSurface(width, height, back_format, multisample, 0);
    if (!surface)
      return false;
    d.SetW(native::off::AutoBackBuffer, surface);
    native::SetRenderTarget(d, 0, surface);
  }
  if (p[9]) {  // EnableAutoDepthStencil
    const u32 surface = native::CreateSurface(width, height, depth_format, multisample, 0);
    if (!surface)
      return false;
    d.SetW(native::off::AutoDepthStencil, surface);
    native::SetDepthStencilSurface(d, surface);
  }
  for (u32 i = 0; i < 0x7C / 4; ++i)
    d.SetW(0x367C + i * 4, p[i]);
  if ((front_format & 0x3FFC0000u) != 0x24900000u)
    d.SetW(0x36BC, (front_format & 0x3F) | 0x28280100u);
  SetScalerParameters(d, p + 0x60 / 4);
  // The default gamma: linear, as a piecewise-linear ramp for the front
  // buffer formats 7 and 0x36 (0x32 counts as 6).
  u32 gamma_format = front_format & 0x3F;
  if (gamma_format == 0x32)
    gamma_format = 6;
  else if (gamma_format == 7)
    gamma_format = 0x36;
  u16 ramp[768];
  if (gamma_format == 7 || gamma_format == 0x36) {
    for (u32 k = 0; k < 128; ++k) {
      const u16 base = u16((0xFFFFu * k) / 0x7F);
      const u16 delta = u16((0xFFFFu * (k + 1)) / 0x7F - base);
      for (u32 c = 0; c < 3; ++c) {
        ramp[c * 256 + k * 2] = base;
        ramp[c * 256 + k * 2 + 1] = delta;
      }
    }
    SetPWLGamma(d, ramp);
  } else {
    for (u32 i = 0; i < 256; ++i) {
      const u16 value = u16((((0x3FFu * i) / 0xFF) & 0x3FF) << 6);
      ramp[i] = ramp[256 + i] = ramp[512 + i] = value;
    }
    SetGammaRamp(d, ramp);
  }
  d.SetW(kDeviceOffsetGammaUpdateFlags, ~0u);  // katamari-nx: 0x4144->0x412C
  return true;
}

// The hardware path (D3D__InitializeHardwareDevice 0x82642300) minus the GPU:
// the device becomes the one D3D internals find through VdGlobalDevice, and
// gets the presentation state and per-device fields they read.
bool InitializeTitleDevice(native::Device d, u32 present_parameters) {
  RtlInitializeCriticalSection(d.va + kDeviceOffsetCriticalSection0);
  RtlInitializeCriticalSection(d.va + kDeviceOffsetCriticalSection1);
  d.SetW(16688, 0);  // katamari-nx: 16712->16688

  // D3D reads the device through the kernel's VdGlobalDevice from any thread
  // (resource locks, blockers).
  if (const u32 global = LoadGuestU32(kVdGlobalDeviceImportSlot))
    *GuestPtr<be_u32>(global) = d.va;

  const float frequency = float(KeQueryPerformanceFrequency());
  const float period = frequency > 0.0f ? 1.0f / frequency : 0.0f;
  d.SetF(kDeviceOffsetPerfFrequency, frequency);
  d.SetF(kDeviceOffsetPerfFrequency + 4, period);
  for (u32 i = 0; i < 41; ++i)
    d.SetW(kDeviceOffsetTitleMinusOne + i * 4, 0xFFFFFFFFu);

  // pgr3-nx (2026-12-01): the game's PresentationInterval (D3DPRESENT_PARAMETERS +52; PGR3 sub_821B53A8 stores 2 there)
  // for frame_cap "Game" (katamari_keys.cpp): Renut presents at the display's pace whatever the game asks.
  if (present_parameters)
    renutSetPresentationInterval(LoadGuestU32(present_parameters + 52));
  return !present_parameters || InitializePresentationParameters(d, present_parameters);
}

// D3D's CDevice teardown (0x82642568) for our devices: they carry the
// no-hardware flag, which skips everything but unbinding. The side buffer is
// part of our device block, and N&B never gives a device a query block.
void UninitializeDevice(native::Device d) {
  if (d.W(native::off::Ring))
    native::UnsetAll(d);
}

// HRESULT Direct3D_CreateDevice(UINT Adapter, D3DDEVTYPE DeviceType, void *pUnused,
//     DWORD BehaviorFlags, D3DPRESENT_PARAMETERS *pPresentParameters,
//     IDirect3DDevice9 **ppReturnedDeviceInterface)   [0x82634990]
// N&B creates two: type 1 (the title's rendering device) and type 2 (D3D's
// own no-hardware device, which N&B keeps alongside).
u32 Direct3D_CreateDevice_hook(u32 /*adapter*/, u32 device_type, u32 /*unused*/,
                               u32 behavior_flags, u32 present_parameters,
                               mapped_u32 out_device) {
#if defined(__SWITCH__)
  // S4ep2-XBLA-nx (s4ep2_prepare_shaders_list, banjo_renut_deko3d.h): the listed shader variants made ready before the game
  // draws, on its thread (once; nothing with the key empty). banjo_renut_deko3d.cpp is in the Switch build only.
  banjo::renut_gpu::deko3d::PrepareListedVariants();
#endif
  if (out_device)
    *out_device = 0u;

  // Every D3D object the renderer creates from here on lives in this heap.
  if (!records::Init())
    return kE_OUTOFMEMORY;

  // The device, its side buffer and fence word share one block of our own
  // guest memory (64 KiB aligned, so each part keeps its 0x80 alignment).
  static_assert(d3d::kDeviceAllocSize % d3d::kDeviceAlignment == 0);
  constexpr u32 kFenceOffset = d3d::kDeviceAllocSize + ((kSideBufferSize + 0x7F) & ~0x7Fu);
  constexpr u32 kBlockSize = kFenceOffset + 0x80;
  u32 block_va = 0;
  {
    std::lock_guard lock(g_free_devices_mutex);
    if (!g_free_devices.empty()) {
      block_va = g_free_devices.back();
      g_free_devices.pop_back();
    }
  }
  if (!block_va)
    block_va = records::AllocPhysicalBlock(kBlockSize);
  const u32 device_va = block_va;
  const u32 side_buffer_va = block_va ? device_va + d3d::kDeviceAllocSize : 0;
  const u32 fence_va = block_va ? device_va + kFenceOffset : 0;
  if (!g_ring_sink)
    g_ring_sink = records::AllocPhysicalBlock(RingSinkSize());
  if (!g_ring_data)
    g_ring_data = records::AllocPhysicalBlock(kRingDataSize);
  if (!device_va || !g_ring_sink || !g_ring_data) {
    RGPU_ERROR("Direct3D_CreateDevice: guest allocation failed");
    return kE_OUTOFMEMORY;
  }
  std::memset(GuestPtr<u8>(device_va), 0, kBlockSize);
  std::memset(GuestPtr<u8>(g_ring_sink), 0, RingSinkSize());

  const native::Device d = native::DeviceAt(device_va);
  auto *device = GuestPtr<d3d::Device>(device_va);
  auto *bytes = d.bytes;
  const bool title_device = device_type != kDeviceTypeNoHardware;
  device->m_ReferenceCount = 1u;
  // Fields every device gets.
  WriteU32(bytes, kDeviceOffsetGlobalQword, LoadGuestU32(kGlobalQwordVa));
  WriteU32(bytes, kDeviceOffsetGlobalQword + 4, LoadGuestU32(kGlobalQwordVa + 4));
  WriteU32(bytes, d3d::kDeviceOffsetCreationThreadId, GuestGetCurrentThreadId());
  WriteU32(bytes, d3d::kDeviceOffsetIsTitleProcess, 0);  // KeGetCurrentProcessType() != 2
  WriteU32(bytes, kDeviceOffsetSideBuffer, side_buffer_va);
  WriteU32(bytes, kDeviceOffsetFenceCompletion, fence_va);
  if (title_device) {
    // The original's default when no ring configuration is requested.
    if (!(behavior_flags & 0x100) && !(behavior_flags & 0x3F000000))
      behavior_flags |= 0xC000000;
    WriteU32(bytes, d3d::kDeviceOffsetBehaviorFlags, behavior_flags);
    // dmc_devil-nx (527367bb): kDeviceOffsetsMinusOne's first two (21532, 21536), not copies of them.
    WriteU32(bytes, kDeviceOffsetsMinusOne[0], 0xFFFFFFFFu);  // katamari-nx: 21560->21532
    WriteU32(bytes, kDeviceOffsetsMinusOne[1], 0xFFFFFFFFu);  // katamari-nx: 21564->21536
  } else {
    for (u32 offset : kDeviceOffsetsMinusOne)
      WriteU32(bytes, offset, 0xFFFFFFFFu);
  }
  // Both run without GPU hardware: no hardware setup in the API state, and
  // fences complete as they are written.
  bytes[kDeviceOffsetFlags] |= kDeviceFlagNoHardware;
  bytes[kDeviceOffsetFlags2] |= kDeviceFlagImmediateFences;
  native::RewindRing(d);

  XenonGpuInitialize(d);
  if (title_device && !InitializeTitleDevice(d, present_parameters)) {
    RGPU_ERROR("Direct3D_CreateDevice: InitializePresentationParameters failed");
    return kE_OUTOFMEMORY;
  }
  InitializeApiState(d);
  if (title_device)
    native::ResetAllState(d);
  native::RewindRing(d);
  // From here the title device's fences complete on the render thread
  // (KickFence). The no-hardware device only records command buffers.
  if (title_device)
    bytes[kDeviceOffsetFlags2] &= u8(~kDeviceFlagImmediateFences);
  else
    native::TrackDeviceTouches(device_va);  // banjo-nx (2026-10-26, banjo_renut_tags): a recording device

  if (out_device)
    *out_device = device_va;
  if (title_device)
    Video::SetGuestDevice(device_va);
  RGPU_INFO("Guest D3D device (type {}) created at {:#010x}", device_type, device_va);
  return 0;  // S_OK
}

// ULONG D3DDevice_Release(D3DDevice*) [0x82634AE8]
// As the original, but on the last release the device block goes back to our
// free list instead of N&B's heap (the original frees the side buffer and the
// raw allocation Direct3D_CreateDevice kept at device - 4).
u32 D3DDevice_Release_hook(u32 device_va) {
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return 0;
  const u32 count = device->m_ReferenceCount;
  if (count != 1) {
    device->m_ReferenceCount = count - 1;
    return count - 1;
  }
  FlushDeferredVertices(device_va);
  UninitializeDevice(native::DeviceAt(device_va));
  device->m_ReferenceCount = 0u;
  RGPU_INFO("Guest D3D device at {:#010x} released", device_va);
  // The title device stays the renderer's until another replaces it.
  if (device_va != Video::GuestDevice()) {
    std::lock_guard lock(g_free_devices_mutex);
    g_free_devices.push_back(device_va);
  }
  return 0;
}

// The GPU starts on the kicked draws: the guest buffers they read are read
// then (FlushVertexFillsLocked), before the fence tells the game it may reuse
// them. Memexport results reach guest memory later, once the GPU has finished
// the frame (detail::CompleteMemExportsLocked); draws that read them sooner
// wait for them (DrawStateLocked).
void KickDevice(d3d::Device *device, u32 device_va) {
  FlushDeferredVertices(device_va);
  // banjo-nx (package 27c): the texture fills too (they were read at the submit, after this fence had let the game
  // rewrite them).
  banjo::renut_gpu::checks::QueueKickFlush();
  KickFence(reinterpret_cast<u8 *>(device));
  native::DeviceAt(device_va).Touch(d3d::kDeviceOffsetFenceTag);  // banjo-nx (2026-10-26, banjo_renut_tags)
}

// PRING CDevice::KickOff() [0x821DFFF0]: hand the ring to the GPU. Nothing
// consumes it here, so rewind it and return the new write pointer. A device
// recording a command buffer (N&B records on worker threads with no-hardware
// devices) would chain its segment into the buffer; its draws are recorded on
// the host (command_buffers.h), so it only rewinds.
u32 KickOff_hook(u32 device_va) {
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return 0;
  if (!IsRecordingCommandBuffer(device_va)) {
    RunReadyCallbacks();
    KickDevice(device, device_va);
  }
  native::RewindRing(native::DeviceAt(device_va));
  return device->m_pRing;
}

// void CDevice::KickOffSegment() [0x821DFC08]
void KickOffSegment_hook(u32 device_va) {
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return;
  if (!IsRecordingCommandBuffer(device_va))
    KickDevice(device, device_va);
  native::RewindRing(native::DeviceAt(device_va));
}

// PRING CDevice::BeginRingBig(DWORD Count) [0x821C7360]: room for Count
// dwords, kicking when the segment is full.
u32 BeginRingBig_hook(u32 device_va, u32 count) {
  const native::Device d = native::DeviceAt(device_va);
  if (!d)
    return 0;
  if (d.W(native::off::Ring) + count * 4 > d.W(native::off::RingLimit))
    native::RewindRing(d);
  return d.W(native::off::Ring);
}

// PRING CDevice::BeginRingManual() [0x82A6DD88]
u32 BeginRingManual_hook(u32 device_va) {
  const native::Device d = native::DeviceAt(device_va);
  return d ? d.W(native::off::Ring) : 0;
}

// Inline data space (vertex data of inline draws, clear rects): scratch that
// nothing reads, handed out in a circle.
u32 RingData(u32 bytes, u32 alignment) {
  if (!g_ring_data || bytes > kRingDataSize / 2)
    return 0;
  if (alignment < 4 || (alignment & (alignment - 1)))
    alignment = 4;
  u32 offset = g_ring_data_offset.fetch_add(bytes + alignment, std::memory_order_relaxed);
  offset %= kRingDataSize / 2;
  offset = (offset + alignment - 1) & ~(alignment - 1);
  return g_ring_data + offset;
}

// void *D3D::RingBufferDeviceAllocate(CDevice*, DWORD Flags, DWORD *pSize,
//     DWORD Alignment) [0x821FC4B8]
u32 RingBufferDeviceAllocate_hook(u32 /*device*/, u32 /*flags*/, mapped_u32 size, u32 alignment) {
  return size ? RingData(u32(*size), alignment) : 0;
}

// void *CDevice inline data allocation (sub_821FC318): from the ring, or from
// the allocator of the command buffer being recorded.
u32 AllocateInlineData_hook(u32 /*device*/, u32 dwords, u32 alignment) {
  return RingData(dwords * 4, alignment);
}

// HRESULT D3DDevice_SetRingBufferParameters(D3DDevice*,
//     const D3DRING_BUFFER_PARAMETERS*) [0x82640090]: would replace the ring
// (and our sink) with a freshly allocated one.
u32 D3DDevice_SetRingBufferParameters_hook(u32 /*device*/, u32 /*parameters*/) {
  return 0;  // S_OK
}

// sasrt-nx (2026-12-03, Carrier Zone: the game thread waited on fences 160-800 ms a second, ~1 a frame; Ocean View and
// Snaking Skies ~7 a second): sasrt_diag_fence_callers groups the waits that waited by the blocker type and the guest's
// return address with the two callers above it (the stack's back chain), and every 10 s logs the costliest.
REXCVAR_DEFINE_BOOL(sasrt_diag_fence_callers, false, "SASRT/Diagnostics",
                    "Every 10 s: the fence waits (CDevice::BlockOnFence) that waited, by blocker type and guest caller "
                    "(return address and two callers above), with their count, time and how many fences were queued "
                    "after the waited one")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
struct FenceCallerStat {
  uint64_t n = 0;
  double ms = 0.0, worst = 0.0;
  int64_t behind = 0;
};
std::mutex g_fence_callers_mutex;
std::unordered_map<uint64_t, FenceCallerStat> g_fence_callers;  // key: type << 56 | lr1 hash ^ lr
std::unordered_map<uint64_t, std::array<u32, 4>> g_fence_caller_names;
std::chrono::steady_clock::time_point g_fence_callers_next{};
void NoteFenceCaller(u32 type, u32 fence, double ms) {
  static std::atomic<int8_t> on_latch{-1};
  int8_t on = on_latch.load(std::memory_order_relaxed);
  if (on < 0) {
    on = REXCVAR_GET(sasrt_diag_fence_callers) ? 1 : 0;
    on_latch.store(on, std::memory_order_relaxed);
  }
  if (!on)
    return;
  u32 lr = 0, c1 = 0, c2 = 0;
  if (auto *ts = rex::runtime::ThreadState::Get()) {
    const PPCContext &c = *ts->context();
    lr = u32(c.lr);
    u32 sp = c.r1.u32;
    for (int i = 0; i < 2 && sp; ++i) {
      const auto *back = GuestPtr<const be_u32>(sp);
      if (!back)
        break;
      const u32 b = *back;
      // Port 517: the back chain only upwards and within 1 MB (one thread's stack): a garbage link is not followed into
      // memory that may not be mapped.
      if (!b || b <= sp || b - sp > (1u << 20))
        break;
      const auto *saved = GuestPtr<const be_u32>(b - 8);
      (i == 0 ? c1 : c2) = saved ? u32(*saved) : 0;
      sp = b;
    }
  }
  const uint64_t key = (uint64_t(type & 0xFF) << 56) ^ (uint64_t(lr) << 24) ^ (uint64_t(c1) * 0x9E3779B1u) ^ c2;
  const int64_t behind = int64_t(int32_t(g_queued_fence.load(std::memory_order_relaxed) - fence));
  std::lock_guard lock(g_fence_callers_mutex);
  FenceCallerStat &s = g_fence_callers[key];
  ++s.n;
  s.ms += ms;
  s.worst = std::max(s.worst, ms);
  s.behind = std::max<int64_t>(s.behind, behind);
  g_fence_caller_names[key] = {type, lr, c1, c2};
  const auto now = std::chrono::steady_clock::now();
  if (now < g_fence_callers_next)
    return;
  g_fence_callers_next = now + std::chrono::seconds(10);
  std::vector<std::pair<uint64_t, FenceCallerStat>> v(g_fence_callers.begin(), g_fence_callers.end());
  std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.ms > b.second.ms; });
  std::string out;
  for (size_t i = 0; i < v.size() && i < 8; ++i) {
    const auto &nm = g_fence_caller_names[v[i].first];
    out += fmt::format("{}type {} lr {:08X} < {:08X} < {:08X}: {} waits {:.1f} ms (worst {:.1f}), up to {} fences behind",
                       i ? "; " : "", nm[0], nm[1], nm[2], nm[3], v[i].second.n, v[i].second.ms, v[i].second.worst,
                       v[i].second.behind);
  }
  RGPU_INFO("[sasrt] fence waits by caller, 10 s (sasrt_diag_fence_callers): {}", out.empty() ? "none" : out);
  g_fence_callers.clear();
  g_fence_caller_names.clear();
}

// void CDevice::BlockOnFence(DWORD Fence, CBlocker::Type, BOOL NoKick)
// [0x8225D370]: every fence wait (D3DDevice_BlockOnFence, resource locks and
// destruction, InvalidateConstants). As the original: kick the fence if no
// KickOff has covered it yet, then wait for it, here for the render thread to
// complete it (KickFence).
// The original polls through CBlocker::Check, which after 5 s without
// progress dumps the GPU's registers and traps.
u32 BlockOnFence_hook(u32 device_va, u32 fence, u32 type, u32 /*no_kick*/) {
  banjo::renut_gpu::CountFenceQuery();  // banjo-nx (package 27c): the stream checks' design
  auto *bytes = GuestPtr<u8>(device_va);
  if (!bytes || !FencePending(bytes, fence))
    return 0;
  // Devices with immediate fences (the command buffer recorders) complete
  // theirs as they write them; the original returns at once for them too.
  if (bytes[kDeviceOffsetFlags2] & kDeviceFlagImmediateFences)
    return 0;
  const bool covered =
      int32_t(fence - g_queued_fence.load(std::memory_order_acquire)) <= 0;
  if (!covered) {
    if (*reinterpret_cast<const be_u32 *>(bytes + kDeviceOffsetInKickOff))
      return 0;
    KickOff_hook(device_va);
  }
  // The fence may wait for callbacks, which this thread runs as the render
  // thread reaches them.
  const auto waiting = std::chrono::steady_clock::now();
  const bool hb_census = ::renut::gpu::host_batch::CensusOn();  // blur-nx (2026-11-18, the census's #8)
  const uint64_t hb_t0 = hb_census ? ::renut::gpu::host_batch::Ticks() : 0;
  for (;;) {
    const uint64_t progress = render_thread::FenceProgress();
    RunReadyCallbacks();
    if (!FencePending(bytes, fence))
      break;
    if (!render_thread::WaitForFenceProgress(progress, std::chrono::milliseconds(2)))
      break;  // no render thread: nothing would complete it
  }
  if (hb_census) {
    ::renut::gpu::host_batch::Add(::renut::gpu::host_batch::kFenceWaits);
    ::renut::gpu::host_batch::Add(::renut::gpu::host_batch::kFenceWaitTicks, ::renut::gpu::host_batch::Ticks() - hb_t0);
    if (!covered)
      ::renut::gpu::host_batch::Add(::renut::gpu::host_batch::kFenceWaitsKicked);
  }
  const double waited_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waiting).count();
  renut::frame_stats::OnGameThreadWait(waited_ms);
  NoteFenceCaller(type, fence, waited_ms);  // sasrt-nx (2026-12-03, sasrt_diag_fence_callers)
  return 0;
}

// BOOL D3DDevice_IsFencePending(DWORD Fence) [0x8225D468]: on the device D3D
// finds through VdGlobalDevice; the current fence is kicked first. Games
// poll it, and the fence may be waiting for callbacks only a guest thread can
// run.
u32 IsFencePending_hook(u32 fence) {
  banjo::renut_gpu::CountFenceQuery();  // banjo-nx (package 27c): the stream checks' design
  RunReadyCallbacks();
  if (!fence)
    return 0;
  const u32 device_va = native::GlobalDevice();
  auto *bytes = GuestPtr<u8>(device_va);
  if (!bytes)
    return 0;
  thread_local u32 s_poll_fence = 0;
  thread_local u32 s_poll_streak = 0;
  thread_local u32 s_unflushed_tag_polls = 0;
  if (fence == *reinterpret_cast<const be_u32 *>(bytes + d3d::kDeviceOffsetFenceTag)) {
    if (fence == s_poll_fence || ++s_unflushed_tag_polls >= 4u) {
      s_unflushed_tag_polls = 0;
      KickOff_hook(device_va);
    }
  }
  const uint64_t progress = render_thread::FenceProgress();
  if (!FencePending(bytes, fence)) {
    s_poll_fence = fence;
    s_poll_streak = 0;
    s_unflushed_tag_polls = 0;
    return 0;
  }
  if (fence == s_poll_fence) {
    if (++s_poll_streak >= 16u) {
      s_poll_streak = 0;
      render_thread::WaitForFenceProgress(progress, std::chrono::milliseconds(1));
      RunReadyCallbacks();
      if (!FencePending(bytes, fence))
        return 0;
    }
  } else {
    s_poll_fence = fence;
    s_poll_streak = 1;
  }
  return 1;
}

// BOOL CBlocker::Check() [0x82634740]: one poll of a D3D wait for the GPU
// (ring space, fence markers, streaming). Fence waits no longer come here
// (BlockOnFence_hook); nothing on the host advances the others.
u32 CBlocker_Check_hook(u32 /*blocker*/) {
  return 0;
}

// ---------------------------------------------------------------------------
// Command buffers
// ---------------------------------------------------------------------------

// D3DCommandBuffer fields.
constexpr u32 kBufferFence = 0x08;
constexpr u32 kBufferInheritTags = 0x18;  // D3DTAGCOLLECTION
constexpr u32 kBufferSetTags = 0x40;      // its copy
constexpr u32 kBufferFlags = 0x6C;        // low nibble: state (2 recording, 1 done, 7 out of memory)
constexpr u32 kBufferFixedMemory = 0x98;  // memory the caller gave it, or 0 for its allocator
constexpr u32 kBufferAllocatorSize = 0xA8;

// D3D::ConfigureForOnePassZPass(CDevice*, BOOL, DWORD TileCount, DWORD Width)
// [0x82641360]: the EDRAM layout of a buffer recorded for a one-pass Z pass.
void ConfigureForOnePassZPass(native::Device d, bool flag, u32 tile_count, u32 width) {
  u8 flags3 = d.B(native::off::Flags3) | 0x20;
  if (flag)
    flags3 |= 0x10;
  d.SetB(native::off::Flags3, flags3);
  const u32 msaa = d.H(native::off::SurfaceInfo) & 3;
  u32 tile_height = 8, tile_width = 32, unit = 80;
  if (msaa == 0) {
    tile_height = 16;
  } else if (msaa != 1) {
    tile_width = 16;
    unit = 40;
  }
  const u32 pitch = (tile_width + width - 1) & ~(tile_width - 1);
  const u32 tiles_per_row = pitch / tile_width;
  for (u32 i = 0; i < tile_count; ++i) {
    const u32 x = d.W(native::off::TileOrigins + i * 8);
    const u32 y = d.W(native::off::TileOrigins + i * 8 + 4);
    d.SetW(0x34AC + i * 4, (y / tile_height) * tiles_per_row + x / tile_width);
  }
  d.SetW(0x34EC, pitch);
  d.SetW(native::off::SurfaceInfo, native::Insert(d.W(native::off::SurfaceInfo), pitch, 18, 14));
  d.Dirty(2, 0x100);
  d.SetW(0x34F0, ((unit + width - 1) / unit) * unit);
  u64 predicated = d.Q(native::off::PredicatedPending2);
  if ((d.B(native::off::Flags3) & 0x20) || (d.W(0x2FFC) & 0xE0000) != 0x40000)
    predicated |= 0x100;
  else
    predicated &= ~u64(0x100);
  d.SetQ(native::off::PredicatedPending2, predicated);
}

// HRESULT D3DDevice_BeginCommandBuffer(D3DDevice*, D3DCommandBuffer*, DWORD Flags,
//     const D3DTAGCOLLECTION *pInheritTags, const D3DRECT *pTilingRects,
//     DWORD TileCount) [0x826291F0] (TU3's build dropped the unused
// pPersistTags before pTilingRects)
// The device records into the buffer: the draws on the host (command_buffers.h),
// so the buffer's segments and the reset of their allocator are left out.
u32 D3DDevice_BeginCommandBuffer_hook(u32 device_va, u32 command_buffer, u32 flags,
                                      u32 inherit_tags, u32 tiling_rects, u32 tile_count) {
  // A Begin*Vertices draw recorded into the previous buffer.
  FlushDeferredVertices(device_va);
  native::Device d = native::DeviceAt(device_va);
  auto *buffer = GuestPtr<be_u32>(command_buffer);
  if (!d || !buffer)
    return 0;
  auto bw = [buffer](u32 offset) -> be_u32 & { return buffer[offset / 4]; };
  bw(kBufferFlags) = native::Insert(bw(kBufferFlags), 2, 0, 4);
  if (const u32 fence = bw(kBufferFence)) {
    ::renut::gpu::census::Scope fence_scope(::renut::gpu::census::kBeginCbFence);  // blur-nx (2026-11-17, audit #22)
    native::BlockOnFence(native::GlobalDevice(), fence);
    bw(kBufferFence) = 0u;
  }
  d.SetW(native::off::CommandBuffer, command_buffer);
  bw(kBufferFlags) = u32(bw(kBufferFlags)) & ~0x70u;
  for (u32 offset : {0x7Cu, 0x80u, 0x84u, 0x70u, 0x90u, 0x74u, 0x78u})
    bw(offset) = 0u;
  d.SetW(0x3BE8, 8);
  d.SetB(native::off::Flags1, d.B(native::off::Flags1) & 0xDF);
  d.SetW(0x3BD8, 0);
  d.SetW(0x3BD4, bw(kBufferAllocatorSize));
  for (u32 offset = 0x3664; offset <= 0x3678; offset += 4)
    d.SetW(offset, 0);
  native::RewindRing(d);

  // The tags the buffer inherits (none set unless given) and its copy.
  auto *tags = GuestPtr<const be_u64>(inherit_tags);
  auto *own = reinterpret_cast<be_u64 *>(reinterpret_cast<u8 *>(buffer) + kBufferInheritTags);
  auto *own_copy = reinterpret_cast<be_u64 *>(reinterpret_cast<u8 *>(buffer) + kBufferSetTags);
  for (u32 i = 0; i < 5; ++i) {
    own[i] = tags ? u64(tags[i]) : 0;
    own_copy[i] = u64(own[i]);
  }
  u32 buffer_flags = bw(kBufferFlags);
  buffer_flags &= ~0x80u;
  buffer_flags &= ~0x8000u;
  buffer_flags |= (((flags << 3) & 0x100) | ((flags >> 4) & 1)) << 7;
  if (flags & 8) {
    d.SetW(native::off::CommandBufferTagMask, ~0u);
    buffer_flags |= 0x400;
  } else {
    d.SetW(native::off::CommandBufferTagMask, 0x400000);
    buffer_flags &= ~0x400u;
  }
  bw(0x78) = 0u;
  buffer_flags &= ~0x21800u;
  bw(kBufferFlags) = buffer_flags;
  d.SetQ(native::off::PredicatedPending2, 0);
  d.SetB(native::off::Flags3, d.B(native::off::Flags3) & 0xCF);
  d.SetB(native::off::Flags, d.B(native::off::Flags) & 0x87);

  if (flags & 3) {
    if (flags & 2) {
      bw(kBufferFlags) = u32(bw(kBufferFlags)) | 0x800;
      d.SetB(native::off::Flags, d.B(native::off::Flags) | 8);
    } else {
      // Its ring allocation list (0x33C0) is the GPU's.
      bw(kBufferFlags) = u32(bw(kBufferFlags)) | 0x1000;
    }
    d.SetW(native::off::TileCount, tile_count);
    d.SetB(native::off::Flags, d.B(native::off::Flags) | 0x30);
    u32 extent_x = 0, extent_y = 0;
    const auto *rects = GuestPtr<const be_u32>(tiling_rects);
    for (u32 i = 0; rects && i < tile_count; ++i) {
      const u32 x1 = rects[i * 4], y1 = rects[i * 4 + 1];
      const u32 x2 = rects[i * 4 + 2], y2 = rects[i * 4 + 3];
      if (extent_x <= x2)
        extent_x = x2;
      if (extent_y <= y2)
        extent_y = y2;
      d.SetW(native::off::TileRects + i * 16, x1);
      d.SetW(native::off::TileRects + i * 16 + 4, y1);
      d.SetW(native::off::TileRects + i * 16 + 8, x2);
      d.SetW(native::off::TileRects + i * 16 + 12, y2);
      d.SetW(native::off::TileOrigins + i * 8, x1 & ~31u);
      d.SetW(native::off::TileOrigins + i * 8 + 4, y1 & ~31u);
    }
    d.SetW(native::off::TilingExtent, extent_x);
    d.SetW(native::off::TilingExtent + 4, extent_y);
    d.SetW(0x34FC, 0);
    d.SetW(0x3328, 2);
    if (flags & 0x40) {
      ConfigureForOnePassZPass(d, (flags >> 7) & 1, tile_count, extent_x);
      bw(kBufferFlags) = u32(bw(kBufferFlags)) | 0x20000;
    }
  }
  if (flags & 4) {
    d.SetB(native::off::Flags, d.B(native::off::Flags) | 0x40);
    d.SetW(0x3318, native::Extract(d.W(native::off::DepthControl), 4, 3));
    if (d.B(native::off::Flags3) & 0x20) {
      u64 predicated = d.Q(native::off::PredicatedPending2) | (u64(1) << 37);
      if (d.W(0x34F0) != (d.W(native::off::SurfaceInfo) & 0x3FFF))
        predicated |= u64(1) << 57;
      d.SetQ(native::off::PredicatedPending2, predicated);
    }
  }
  d.SetW(native::off::PredicationSet, 0);
  native::UpdateTilePredicated(d);
  d.SetW(native::off::Predication, ~0u);
  d.SetW(native::off::RunPredicationState, 0);
  d.SetW(native::off::TilePredication, 0);
  d.SetW(native::off::RunPredication, 0);
  // The buffer starts with no fetch constants, and dirty in everything it does
  // not inherit.
  std::memset(d.bytes + native::off::TextureFetch, 0, 0x300);
  d.TouchRange(native::off::TextureFetch, 0x300);  // banjo-nx (2026-10-26, banjo_renut_tags)
  for (u32 i = 0; i < 5; ++i)
    d.SetPending(i, ~u64(own[i]));
  static uint32_t begin_logged = 0;  // halo3-nx (2026-11-03): what this game's recordings inherit
  if (begin_logged < 8) {
    ++begin_logged;
    RGPU_INFO("BeginCommandBuffer {:08X} on device {:08X} (global {:08X}): flags {:X}, inherit tags {:016X} {:016X} {:016X} "
              "{:016X} {:016X}, RT0 {:08X}, depth {:08X}",
              command_buffer, device_va, native::GlobalDevice(), flags, u64(own[0]), u64(own[1]), u64(own[2]), u64(own[3]),
              u64(own[4]), d.W(d3d::kDeviceOffsetRenderTargets), d.W(d3d::kDeviceOffsetDepthStencil));
  }

  BeginRecording(device_va, command_buffer);
  return 0;
}

// HRESULT D3DDevice_EndCommandBuffer(D3DDevice*) [0x82640DE8]
// The state left dirty would be written into the buffer (Flags bit 5 at
// Begin); then everything is unbound, and the device is pointed at its side
// buffer until the next Begin.
u32 D3DDevice_EndCommandBuffer_hook(u32 device_va) {
  FlushDeferredVertices(device_va);
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return 0;
  auto *buffer = GuestPtr<be_u32>(d.W(native::off::CommandBuffer));
  if (buffer && (u32(buffer[kBufferFlags / 4]) & 0x8000)) {
    d.TouchTags();  // banjo-nx (2026-10-26, banjo_renut_tags)
    for (u32 i = 0; i < 5; ++i)
      d.SetPending(i, 0);
  }
  native::UnsetAll(d);
  // A buffer in fixed memory reports running out of it here; recorded on the
  // host, it does not.
  if (buffer) {
    if (u32(buffer[kBufferFlags / 4]) & 0x1000)
      buffer[0x78 / 4] = 0u;  // its ring allocation list: none
  }
  d.SetW(native::off::CommandBuffer, 0);
  if (buffer) {
    const u32 end = d.W(native::off::Ring) + 4;
    buffer[0x88 / 4] = end;
    buffer[0x8C / 4] = d.W(native::off::RingLimit);
    buffer[0x90 / 4] = native::GpuAddress(end) - 0x40000000u;
  }
  const bool out_of_memory = (d.B(native::off::Flags1) & 0x20) != 0;
  if (buffer)
    buffer[kBufferFlags / 4] = native::Insert(buffer[kBufferFlags / 4], out_of_memory ? 7 : 1, 0, 4);
  // CDevice::MarkAsOutOfMemory: the device writes nowhere until the next Begin.
  native::RewindRing(d);
  d.SetB(native::off::Flags1, d.B(native::off::Flags1) | 0x20);
  return out_of_memory ? kE_OUTOFMEMORY : 0;
}

// void D3DDevice_RunCommandBuffer(D3DDevice*, D3DCommandBuffer*,
//     DWORD PredicationSelect) [0x821F1A78]
// Replaces the original, which would send the buffer's packets to the GPU
// (and on a no-hardware device append to a buffer being recorded).
void D3DDevice_RunCommandBuffer_hook(u32 device_va, u32 command_buffer,
                                     u32 /*predication_select*/) {
  if (!command_buffer)
    return;
  if (IsRecordingCommandBuffer(device_va)) {
    RecordRun(device_va, command_buffer);
  } else {
    RunReadyCallbacks();
    QueueRunCommandBuffer(device_va, command_buffer);
  }
}

// void D3DDevice_Swap(D3DDevice *pDevice, D3DBaseTexture *pFrontBuffer,
//     const D3DVIDEO_SCALER_PARAMETERS *pParameters) [0x822554F8]
// The frame goes to the render thread, which presents it; the game thread
// goes on with the next one, waiting only when it is more than
// render_thread::kMaxFramesAhead ahead.
void D3DDevice_Swap_hook(u32 device_va, u32 front_buffer, u32 parameters) {
  // banjo-nx (2026-10-20, from sa2-nx, banjo_renut_core_layout, the Switch): once, the guest main thread alone on core 0,
  // the other guest threads on cores 1-2 (preferring 2: the render thread is pinned to core 1 at a higher priority).
  // Before, every guest thread could run on any core, time-sliced at their priority (0x3B).
  static bool core_layout_done = false;
  if (!core_layout_done) {
    core_layout_done = true;
#if REX_PLATFORM_SWITCH
    if (REXCVAR_GET(banjo_renut_core_layout)) {
      const uint32_t moved = RexSetGuestThreadCoreLayout(0, 0x6, 2);
      RGPU_INFO("[renut] banjo_renut_core_layout: the guest main thread on core 0, the other guest threads on cores "
                "1-2 ({} threads set)", moved);
    }
#endif
  }
  TryApplyWatchdogsRenderConfigPreset();
  renut::frame_stats::OnGameFrame();
  native::HeaderSeqFrame();  // Port 711: rotate setter header sequence per frame
  // blur-nx (2026-11-17): the game frames the captures' video waits on (banjo_video_s) and the D3D census reads, counted
  // here rather than in the Present hook (hooks/draw.cpp, which ends in this hook through native::Swap): Blur swaps
  // without Present, so the count stayed 0 and the video never got its first frame (no file in any Ryujinx run).
  g_banjo_game_frames.fetch_add(1, std::memory_order_relaxed);
  rex::latency::NoteGuestSwap();  // banjo-nx (2026-10-19, input latency): the probe
  const uint64_t swap_ordinal = rex::latency::SwapCount();
  FlushDeferredVertices(device_va);
  SnapshotDeltasNewFrame();  // banjo-nx (2026-10-20, from sa2-nx, banjo_renut_snapshot_deltas)

  // What the original does after handing the frame to the video hardware:
  // count the swap, record the frame's fence tag, and end the frame with a
  // KickOff, whose fence completes once the render thread gets there.
  auto *device = GuestPtr<u8>(device_va);
  if (device) {
    auto word = [device](u32 offset) -> be_u32 & {
      return *reinterpret_cast<be_u32 *>(device + offset);
    };
    word(d3d::kDeviceOffsetSwapCount) = u32(word(d3d::kDeviceOffsetSwapCount)) + 1;
    const u32 fence_tag = word(d3d::kDeviceOffsetFenceTag);
    word(d3d::kDeviceOffsetSwapFenceTag) = fence_tag;
    word(d3d::kDeviceOffsetPresentFenceTag) = fence_tag;
    native::DeviceAt(device_va).Touch(d3d::kDeviceOffsetSwapFenceTag);  // banjo-nx (2026-10-26, banjo_renut_tags)
    device[d3d::kDeviceOffsetSwapFlags] &= u8(~d3d::kSwapFlagPending);
    // banjo-nx (package 27c): the frame's last vertex and texture fills are read here, before the Swap's fence
    // completes. They were read at the present, after it: the game, told the frame was done, could rewrite a dynamic
    // buffer for the next frame first, and the frame's last draws (the composite, the HUD) took the new bytes.
    banjo::renut_gpu::checks::QueueKickFlush();
    KickFence(device);
    // banjo-nx (2026-10-20, banjo_renut_game_gamma): the device's gamma ramp (StoreGamma's +0x3A9C) for the present.
    Video::NoteGameGamma(device + kDeviceOffsetGammaRamp, g_gamma_piecewise);  // katamari-nx: 0x3A9C->0x3A84; halo3-nx: the form
  }

  // Port 161 (from fnxf_xiii, its note of 2026-11-05; banjo_renut_bookkeeping_after_present): the frame's bookkeeping
  // (texture and stream-cache frames, the resolution latch, the memory report, the idle pipelines and spare buffers)
  // after the present: the frame goes to the GPU and the display first, and the bookkeeping runs while the GPU draws
  // it (fnxf_xiii's vsync timing: 15-37 ms spikes in it held the submit back, and the frame missed its refresh). It
  // still comes before the next frame's commands (one render thread).
  static const bool after = REXCVAR_GET(banjo_renut_bookkeeping_after_present);
  // Port 169 (banjo_renut_scaler_crop): the scaler's source rect, given (D3DVIDEO_SCALER_PARAMETERS: a D3DRECT first) or
  // the device's own (SetScalerParameters' copy at +0x3584).
  static const bool crop = REXCVAR_GET(banjo_renut_scaler_crop);
  std::array<i32, 4> scaler{};
  if (crop) {
    const be_u32 *p = parameters ? GuestPtr<const be_u32>(parameters)
                                 : (device_va ? GuestPtr<const be_u32>(device_va + kDeviceOffsetScalerParameters)
                                              : nullptr);
    if (p)
      for (int i = 0; i < 4; ++i)
        scaler[i] = i32(u32(p[i]));
  }
  bool has_front_fetch = false;
  d3d::TextureFetchConstant front_fetch{};
  if (const auto *hdr = front_buffer ? GuestPtr<const d3d::BaseTexture>(front_buffer) : nullptr) {
    front_fetch = hdr->Format;
    has_front_fetch = true;
  }
  render_thread::QueueFrame([front_buffer, swap_ordinal, scaler, has_front_fetch, front_fetch] {
    PresentImage image;
    {
      std::lock_guard lock(State().mutex);
      u32 resolved_va = front_buffer;
      const d3d::TextureFetchConstant *fetch_ptr = has_front_fetch ? &front_fetch : nullptr;
      image = crop ? FrontBufferImageLocked(front_buffer, scaler.data(), fetch_ptr, &resolved_va)
                   : FrontBufferImageLocked(front_buffer, fetch_ptr, &resolved_va);
      if (image.texture)
        State().last_front_buffer = resolved_va;
      if (!after) {
        AdvanceTextureFrameLocked();
        AdvanceStreamCacheFrameLocked();
        LatchResolutionScaleLocked();
      }
    }
    if (!after) {
      MaybeReportMemory();
      ReleaseIdlePrebuiltPipelines();  // banjo-nx (2026-10-28, the heap)
      ReleaseSpareBuffersWhenHeapShort();
    }
    // The front buffer is the texture the game resolved the frame into.
    Video::NotePresentingSwap(swap_ordinal);  // banjo-nx (2026-10-20): the probe's "input -> GPU done"
    Video::Present(image.texture ? &image : nullptr);
    if (after) {
      rex::latency::NotePresented(swap_ordinal);  // banjo-nx (2026-10-19, input latency)
      banjo::display_sync::NotePresented(swap_ordinal);  // banjo-nx (2026-10-19, latency batch 3)
      {
        std::lock_guard lock(State().mutex);
        ::renut::gpu::SyncPipelineListLocked();  // banjo-nx (2026-10-20): the list's new records to the card
        AdvanceTextureFrameLocked();
        AdvanceStreamCacheFrameLocked();
        LatchResolutionScaleLocked();
      }
      MaybeReportMemory();
      ReleaseIdlePrebuiltPipelines();  // banjo-nx (2026-10-28, the heap)
      ReleaseSpareBuffersWhenHeapShort();
      return;
    }
    {
      std::lock_guard lock(State().mutex);
      ::renut::gpu::SyncPipelineListLocked();  // banjo-nx (2026-10-20): the list's new records to the card
    }
    rex::latency::NotePresented(swap_ordinal);  // banjo-nx (2026-10-19, input latency)
    banjo::display_sync::NotePresented(swap_ordinal);  // banjo-nx (2026-10-19, latency batch 3)
  });
  RunReadyCallbacks();

  if (device) {
    native::RewindRing(native::DeviceAt(device_va));
    native::ResetAllState(native::DeviceAt(device_va));
  }
  renutFrameLimit();  // katamari-nx: the player's frame_cap; the game's frames end here (it never calls Present)
}

// void D3DDevice_InsertCallback(D3DDevice*, D3DCALLBACKTYPE, D3DCALLBACK pCallback,
//                               DWORD Context) [0x821CAF18]
// The GPU would call pCallback(Context) on reaching this point in the ring,
// and the caller may reuse whatever the preceding work reads once it runs: it
// runs once the render thread has read that work's data (callbacks.h). N&B's
// callers: EndTiling (D3D's WorkerDpc) and the XMV renderer
// (CCalVideoRenderer::Render 0x82A6A4C0, which counts frames in flight until
// IXMediaXmvPlayer_Resume and frees itself after the last).
void D3DDevice_InsertCallback_hook(u32 device, u32 /*type*/, u32 callback, u32 context) {
  if (!callback)
    return;
  FlushDeferredVertices(device);
  RunReadyCallbacks();
  InsertCallback(callback, context);
}

// ---------------------------------------------------------------------------
// Device queries, thread ownership, presentation state
// ---------------------------------------------------------------------------

constexpr u32 kDeviceOffsetReferenceCount = 0x3C;
constexpr u32 kDeviceOffsetOwnerThread = 0x2A88;
constexpr u32 kDeviceCapsVa = 0x8203BDF0;  // N&B's constant D3DCAPS9 (katamari-nx: 0x82161B30->0x820FC1F8)
constexpr u32 kDeviceCapsSize = 0x130;
// katamari-nx: XDK 2.0.5632 has no D3D_IsFusion and no such word (N&B's 0x82DC67D4); 0 = not a Fusion GPU.
constexpr u32 kFusionVa = 0;      // non-zero on a Fusion GPU

// ULONG D3DDevice_AddRef(D3DDevice*) [0x82634AD0]
u32 D3DDevice_AddRef_hook(u32 device_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return 0;
  const u32 count = d.W(kDeviceOffsetReferenceCount) + 1;
  d.SetW(kDeviceOffsetReferenceCount, count);
  return count;
}

// void D3DDevice_AcquireThreadOwnership(D3DDevice*) [0x82634B40]
void D3DDevice_AcquireThreadOwnership_hook(u32 device_va) {
  native::Device d = native::DeviceAt(device_va);
  if (d)
    d.SetW(kDeviceOffsetOwnerThread, GuestGetCurrentThreadId());
}

// void D3DDevice_ReleaseThreadOwnership(D3DDevice*) [0x82634B80]
void D3DDevice_ReleaseThreadOwnership_hook(u32 device_va) {
  native::Device d = native::DeviceAt(device_va);
  std::atomic_thread_fence(std::memory_order_seq_cst);  // eieio
  if (d)
    d.SetW(kDeviceOffsetOwnerThread, 0);
}

// void D3DDevice_GetDeviceCaps(D3DDevice*, D3DCAPS9*) [0x82641480]
void D3DDevice_GetDeviceCaps_hook(u32 /*device*/, u32 caps_va) {
  auto *caps = GuestPtr<u8>(caps_va);
  const auto *source = GuestPtr<const u8>(kDeviceCapsVa);
  if (caps && source)
    std::memcpy(caps, source, kDeviceCapsSize);
}

// void D3DDevice_GetDisplayMode(D3DDevice*, UINT iSwapChain, D3DDISPLAYMODE*)
// [0x82641498]: width, height, refresh rate, format.
void D3DDevice_GetDisplayMode_hook(u32 device_va, u32 /*swap_chain*/, mapped_u32 mode) {
  const native::Device d = native::DeviceAt(device_va);
  if (!d || !mode)
    return;
  mode[0] = d.W(0x367C);
  mode[1] = d.W(0x3680);
  mode[2] = d.W(0x55CC);
  mode[3] = d.W(0x3684);
}

// void D3DDevice_BlockOnFence(DWORD Fence) [0x8225D1D0]: on the device D3D
// finds through VdGlobalDevice.
void D3DDevice_BlockOnFence_hook(u32 fence) {
  if (fence)
    native::BlockOnFence(native::GlobalDevice(), fence);
}

// void D3D::SynchronizeToPresentationInterval(CDevice*, BOOL) [0x82258778]:
// its swap callback (SwapCallback) and the waits around it go into the ring;
// the swap is then pending.
void D3D_SynchronizeToPresentationInterval_hook(u32 device_va, u32 /*immediate*/) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  native::SetPredication(d, 0);
  d.SetB(native::off::Flags1, d.B(native::off::Flags1) | d3d::kSwapFlagPending);
}

// void D3DResource_GetDevice(D3DResource*, D3DDevice**) [0x8263D4B8]: the
// device D3D finds through VdGlobalDevice, referenced.
void D3DResource_GetDevice_hook(u32 /*resource*/, mapped_u32 out_device) {
  const u32 device = native::GlobalDevice();
  if (device)
    D3DDevice_AddRef_hook(device);
  if (out_device)
    *out_device = device;
}

// BOOL D3D::IsFusion() [0x82BC8078]
u32 D3D_IsFusion_hook() {
  return kFusionVa && LoadGuestU32(kFusionVa) != 0 ? 1 : 0;
}

// D3D's gamma tables (sub_82659140, _Gamma_sRGB 0x82659090): 1024 entries
// taking a 10-bit value through the display's gamma (VdGetCurrentDisplayGamma).
// Inverse goes from the display's curve to linear. D3D caches the table per
// display gamma (unk_82FB2558); it is computed per call here.
float Fmsubs(float a, float b, float c) {
  return std::fmaf(a, b, -c);
}

float Bits(u32 bits) {
  return std::bit_cast<float>(bits);
}

float GammaSRGB(float v, bool inverse) {
  if (inverse) {
    return v > 0.04045 ? float(std::pow(double((v + Bits(0x3D6147AE)) * Bits(0x3F72A76F)), 2.4000000953674316))
                       : v * Bits(0x3D9E8391);
  }
  return v > 0.0031308 ? Fmsubs(float(std::pow(double(v), 0.4166666567325592)), Bits(0x3F870A3D),
                                Bits(0x3D6147AE))
                       : v * Bits(0x414EB852);
}

std::mutex g_gamma_scratch_mutex;
std::atomic<u32> g_gamma_scratch{0};

std::array<u16, 1024> GammaTable(bool inverse) {
  // Guest words for the kernel's outputs.
  u32 scratch = g_gamma_scratch.load(std::memory_order_acquire);
  if (!scratch) {
    std::lock_guard<std::mutex> lock(g_gamma_scratch_mutex);
    scratch = g_gamma_scratch.load(std::memory_order_relaxed);
    if (!scratch) {
      void *host = records::AllocRaw(8);
      scratch = host ? REX_KERNEL_MEMORY()->HostToGuestVirtual(host) : 0u;
      g_gamma_scratch.store(scratch, std::memory_order_release);
    }
  }
  u32 type = 0;
  float gamma = 0.0f;
  if (scratch) {
    VdGetCurrentDisplayGamma(scratch, scratch + 4);
    type = LoadGuestU32(scratch);
    gamma = std::bit_cast<float>(LoadGuestU32(scratch + 4));
  }
  std::array<u16, 1024> table{};
  for (u32 i = 0; i < 1024; ++i) {
    float v = float(i) * Bits(0x3A802008);  // flt_8219F708, 1 / 1023
    if (!inverse) {
      v = v > 0.04045 ? float(std::pow(double((v + Bits(0x3D6147AE)) * Bits(0x3F72A76F)), 2.4000000953674316))
                      : v * Bits(0x3D9E8391);
    }
    float out;
    if (type == 1) {
      out = GammaSRGB(v, inverse);
    } else if (type == 3) {
      out = float(std::pow(double(v), double(inverse ? gamma : 1.0f / gamma)));
    } else if (inverse) {
      out = v < 0.0812 ? v * Bits(0x3E638E39)
                       : float(std::pow(double((v + Bits(0x3DCAC083)) * Bits(0x3F68F065)), 2.222222328186035));
    } else {
      out = v < 0.018 ? v * 4.5f
                      : Fmsubs(float(std::pow(double(v), 0.44999998807907104)), Bits(0x3F8CAC08),
                               Bits(0x3DCAC083));
    }
    if (inverse) {
      out = out > 0.0031308 ? Fmsubs(float(std::pow(double(out), 0.4166666567325592)), Bits(0x3F870A3D),
                                     Bits(0x3D6147AE))
                            : out * Bits(0x414EB852);
    }
    const i32 value = native::TruncateToI32(std::fma(double(out), 1023.0, 0.5));
    table[i] = u16(std::clamp(value, 0, 0x3FF));
  }
  return table;
}

// The device's gamma (kDeviceOffsetGammaRamp, with the device's other offsets above: red, green, blue, 256 words
// each) for the display to pick up; the renderer presents without it.

void StoreGamma(native::Device d, const be_u16 (&corrected)[768]) {
  if (std::memcmp(corrected, d.bytes + kDeviceOffsetGammaRamp, sizeof(corrected)) == 0)
    return;
  if (KeGetCurrentProcessType() != 2) {
    // The display's pending copy takes the previous ramp first.
    const u32 pending = d.W(0x5F2C);
    if (pending && !(d.W(0x5F30) & 0x80000000u)) {
      if (auto *dest = GuestPtr<u8>(pending))
        std::memcpy(dest, d.bytes + kDeviceOffsetGammaRamp, sizeof(corrected));
    }
    d.SetW(0x5F30, d.W(0x5F30) | 0x80000000u);
  }
  std::memcpy(d.bytes + kDeviceOffsetGammaRamp, corrected, sizeof(corrected));
  d.SetW(kDeviceOffsetGammaUpdateFlags, d.W(kDeviceOffsetGammaUpdateFlags) | 2);  // katamari-nx: 0x4144->0x412C
}

// D3DDevice_SetGammaRamp's work: the ramp (D3DGAMMARAMP, 3 x 256 words)
// through the gamma table (GammaRampCorrected 0x826593F8).
void SetGammaRamp(native::Device d, const u16 *ramp) {
  g_gamma_piecewise = false;  // halo3-nx
  const std::array<u16, 1024> table = GammaTable(false);
  be_u16 corrected[768];
  for (u32 i = 0; i < 768; ++i)
    corrected[i] = u16((table[ramp[i] >> 6] & 0x3FF) << 6);
  StoreGamma(d, corrected);
}

// D3DDevice_SetPWLGamma's: D3DPWLGAMMA (3 x 128 {base, delta}) through the
// table (sub_82659490), each segment's end clamped to 0x3FF.
void SetPWLGamma(native::Device d, const u16 *pwl) {
  g_gamma_piecewise = true;  // halo3-nx
  const std::array<u16, 1024> table = GammaTable(false);
  be_u16 corrected[768];
  for (u32 c = 0; c < 3; ++c) {
    for (u32 i = 0; i < 128; ++i) {
      const u32 at = c * 256 + i * 2;
      const u32 base = pwl[at] >> 6;
      const u32 end = std::min(base + (pwl[at + 1] >> 6), 0x3FFu);
      corrected[at] = u16((table[base] & 0x3FF) << 6);
      corrected[at + 1] = u16(((table[end] - table[base]) & 0x3FF) << 6);
    }
  }
  StoreGamma(d, corrected);
}

void ReadRamp(u32 ramp_va, u16 (&ramp)[768]) {
  const auto *guest = GuestPtr<const be_u16>(ramp_va);
  for (u32 i = 0; i < 768; ++i)
    ramp[i] = guest ? u16(guest[i]) : 0;
}

// void D3DDevice_SetGammaRamp(D3DDevice*, const D3DGAMMARAMP*) [0x8261FA08]
// (TU3's build dropped the unused Flags between them)
void D3DDevice_SetGammaRamp_hook(u32 device_va, u32 ramp_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d || !ramp_va)
    return;
  u16 ramp[768];
  ReadRamp(ramp_va, ramp);
  SetGammaRamp(d, ramp);
}

// Port 173 (from rehatched-nx, its commit 9d93d896): XDK 2.0.9407 (and 11164, docs/xdk-notes.md) keeps the Flags
// argument, (D3DDevice*, DWORD Flags, ramp): the two-argument hooks would read Flags as the ramp's address. ilomilo-nx
// (2026-11-25): XDK 2.0.5632 keeps it too: Katamari's SetGammaRamp sub_824DE218 and SetPWLGamma sub_824DE2F8 both begin
// mr r31,r3; mr r4,r5; li r5,0 (the ramp is r5), so the base binds these forms
// (renut-ultimate port 286); a port at any XDK checks its own and binds these at the two functions' addresses in place of
// the two-argument hooks (BANJO_RENUT_HOOK(sub_<address>, D3DDevice_SetGammaRamp_flags_hook), and the PWL one).
void D3DDevice_SetGammaRamp_hook(u32 device_va, u32 ramp_va);
void D3DDevice_SetPWLGamma_hook(u32 device_va, u32 pwl_va);
[[maybe_unused]] void D3DDevice_SetGammaRamp_flags_hook(u32 device_va, u32 /*flags*/, u32 ramp_va) {
  D3DDevice_SetGammaRamp_hook(device_va, ramp_va);
}
[[maybe_unused]] void D3DDevice_SetPWLGamma_flags_hook(u32 device_va, u32 /*flags*/, u32 pwl_va) {
  D3DDevice_SetPWLGamma_hook(device_va, pwl_va);
}

// void D3DDevice_SetPWLGamma(D3DDevice*, const D3DPWLGAMMA*) [0x8261FAD0]
// (TU3's build dropped the unused Flags between them)
void D3DDevice_SetPWLGamma_hook(u32 device_va, u32 pwl_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d || !pwl_va)
    return;
  u16 pwl[768];
  ReadRamp(pwl_va, pwl);
  SetPWLGamma(d, pwl);
}

// The D3D internals Direct3D_CreateDevice and D3DDevice_Release run, for any
// other caller.
void D3D_XenonGpu_Initialize_hook(u32 device) {
  XenonGpuInitialize(native::DeviceAt(device));
}
void D3D_InitializeApiState_hook(u32 device) {
  InitializeApiState(native::DeviceAt(device));
}
u32 D3D_InitializePresentationParameters_hook(u32 device, u32 parameters) {
  // Port 512 (vivapinata-nx 7cd9761f, 2026-12-02): port 496's frame_cap "Game" read the presentation interval only in
  // InitializeTitleDevice (Direct3D_CreateDevice's path). A game that sets its device up with its own init calls this
  // instead (Viva Pinata: sub_821C0480 calls the init sub_8246BB88 itself), so "Game" never saw its interval 2 and
  // paced as "Off". Every path through the presentation parameters passes here: read it here as well (a reset's new
  // parameters too). frame_cap "Off" or a number still decides as before.
  if (parameters)
    renutSetPresentationInterval(LoadGuestU32(parameters + 52));
  return InitializePresentationParameters(native::DeviceAt(device), parameters) ? 1 : 0;
}
void D3D_CDevice_Uninitialize_hook(u32 device) {
  UninitializeDevice(native::DeviceAt(device));
}

} // namespace

namespace renut::gpu::native {

void RewindRing(Device device) {
  if (!device || !g_ring_sink)
    return;
  device.SetW(off::Ring, g_ring_sink);
  device.SetW(off::RingLimit, g_ring_sink + RingSinkSize());
  device.SetW(off::RingGuarantee, g_ring_sink + RingSinkSize() - kRingSinkGuaranteeMargin);
}

u32 KickOff(u32 device_va) {
  return KickOff_hook(device_va);
}

void BlockOnFence(u32 device_va, u32 fence) {
  BlockOnFence_hook(device_va, fence, 0, 0);
}

u32 GlobalDevice() {
  const u32 global = LoadGuestU32(kVdGlobalDeviceImportSlot);
  return global ? LoadGuestU32(global) : 0;
}

void Swap(u32 device_va, u32 front_buffer, u32 parameters) {
  D3DDevice_Swap_hook(device_va, front_buffer, parameters);
}

// CDevice::SetFence (0x82246420): with immediate fences the device writes the
// completion itself (unless +0x541C is set); otherwise the fence completes on
// the render thread, as a KickOff's. A device recording a command buffer
// would put it into the buffer, which runs on the host.
void SetFence(u32 device_va) {
  auto *bytes = GuestPtr<u8>(device_va);
  if (!bytes)
    return;
  if (bytes[kDeviceOffsetFlags2] & kDeviceFlagImmediateFences) {
    Device d = DeviceAt(device_va);
    const u32 fence = d.W(off::FenceTag);
    if (!d.W(off::FenceNoWrite)) {  // port 435: named in d3d_native.h
      if (auto *completion = GuestPtr<be_u32>(d.W(off::FenceCompletion))) {
        completion[0] = fence;
        completion[1] = (d.W(off::FenceRingBits) & 3) | d.W(off::Ring);  // port 435
      }
    }
    d.SetW(off::FenceTag, fence + 2);
    return;
  }
  if (!IsRecordingCommandBuffer(device_va))
    KickDevice(GuestPtr<d3d::Device>(device_va), device_va);
}

} // namespace renut::gpu::native

// ---------------------------------------------------------------------------
// Watch Dogs TU4 device, ring, sync, fence & command buffer hooks (XDK 21256)
// ---------------------------------------------------------------------------

REX_EXTERN(__imp__sub_824DDB60);  // Direct3D_CreateDevice, the original
REX_EXTERN(__imp__sub_824F0280);  // D3D::InitializePresentationParameters
REX_EXTERN(__imp__sub_824EF8B0);  // D3D::InitializeApiState

namespace {

void WatchDogsCreateDevice(PPCContext &ctx, uint8_t *base) {
  const u32 device_type = ctx.r4.u32;
  u32 behavior_flags = ctx.r6.u32;
  const u32 present_parameters = ctx.r7.u32;
  const u32 out_va = ctx.r8.u32;
  const bool title_device = device_type != kDeviceTypeNoHardware;
  if (!records::Init()) {
    ctx.r3.u64 = kE_OUTOFMEMORY;
    return;
  }
  if (!g_ring_sink)
    g_ring_sink = records::AllocPhysicalBlock(RingSinkSize());
  if (!g_ring_data)
    g_ring_data = records::AllocPhysicalBlock(kRingDataSize);
  const u32 fence_va = records::AllocPhysicalBlock(0x80 + 0x20);
  if (!g_ring_sink || !g_ring_data || !fence_va) {
    RGPU_ERROR("Direct3D_CreateDevice: guest allocation failed");
    ctx.r3.u64 = kE_OUTOFMEMORY;
    return;
  }
  std::memset(GuestPtr<u8>(g_ring_sink), 0, RingSinkSize());
  std::memset(GuestPtr<u8>(fence_va), 0, 0x80 + 0x20);

  // Create Watch Dogs's no-hardware device using its own CreateDevice so all XDK 21256
  // private structures are initialized natively by Watch Dogs.
  ctx.r4.u64 = kDeviceTypeNoHardware;
  {
    ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
    __imp__sub_824DDB60(ctx, base);
  }
  if (ctx.r3.u32 != 0)
    return;
  const u32 device_va = LoadGuestU32(out_va);
  native::Device d = native::DeviceAt(device_va);
  if (!d) {
    ctx.r3.u64 = kE_OUTOFMEMORY;
    return;
  }
  u8 *bytes = d.bytes;
  bytes[kDeviceOffsetFlags2] &= u8(~0x20);
  bytes[kDeviceOffsetFlags2] |= kDeviceFlagImmediateFences;
  WriteU32(bytes, kDeviceOffsetFenceCompletion, fence_va);
  WriteU32(bytes, 11028, fence_va + 0x80);
  native::RewindRing(d);

  if (title_device) {
    RtlInitializeCriticalSection(device_va + kDeviceOffsetCriticalSection0);
    RtlInitializeCriticalSection(device_va + kDeviceOffsetCriticalSection1);
    if (const u32 global = LoadGuestU32(kVdGlobalDeviceImportSlot))
      *GuestPtr<be_u32>(global) = device_va;
    if (!(behavior_flags & 0x100) && !(behavior_flags & 0x3F000000))
      behavior_flags |= 0xC000000;
    WriteU32(bytes, d3d::kDeviceOffsetBehaviorFlags, behavior_flags);
    WriteU32(bytes, kDeviceOffsetsMinusOne[0], 0xFFFFFFFFu);
    WriteU32(bytes, kDeviceOffsetsMinusOne[1], 0xFFFFFFFFu);
    const float frequency = float(KeQueryPerformanceFrequency());
    d.SetF(kDeviceOffsetPerfFrequency, frequency);
    d.SetF(kDeviceOffsetPerfFrequency + 4, frequency > 0.0f ? 1.0f / frequency : 0.0f);
    if (present_parameters) {
      if (const auto *pp = GuestPtr<const be_u32>(present_parameters))
        renutSetPresentationInterval(u32(pp[13]));
      ctx.r3.u64 = device_va;
      ctx.r4.u64 = present_parameters;
      {
        ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
        __imp__sub_824F0280(ctx, base);
      }
      if (!ctx.r3.u32) {
        RGPU_ERROR("Direct3D_CreateDevice: InitializePresentationParameters failed");
        ctx.r3.u64 = kE_OUTOFMEMORY;
        return;
      }
    }
    ctx.r3.u64 = device_va;
    {
      ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
      __imp__sub_824EF8B0(ctx, base);
    }
    native::RewindRing(d);
    bytes[kDeviceOffsetFlags2] &= u8(~kDeviceFlagImmediateFences);
    Video::SetGuestDevice(device_va);
  } else {
    native::TrackDeviceTouches(device_va);
  }
  TryApplyWatchdogsRenderConfigPreset();
  RGPU_INFO("Guest D3D device (type {}) created at {:#010x}", device_type, device_va);
  ctx.r3.u64 = 0;  // S_OK
}

void WatchDogsSynchronizeToPresentationInterval_hook(u32 device_va, u32 /*immediate*/) {
  native::Device d = native::DeviceAt(device_va);
  if (d)
    d.SetB(d3d::kDeviceOffsetSwapFlags, d.B(d3d::kDeviceOffsetSwapFlags) | d3d::kSwapFlagPending);
}

}  // namespace

WD_RENUT_HOOK_RAW(sub_824DDB60) {  // Direct3D_CreateDevice
  WatchDogsCreateDevice(ctx, base);
}
WD_RENUT_HOOK(sub_824DCCA8, WatchDogsSynchronizeToPresentationInterval_hook);  // D3D_SynchronizeToPresentationInterval
WD_RENUT_HOOK(sub_8242AD28, KickOff_hook);                                     // D3D_CDevice_KickOff
WD_RENUT_HOOK(sub_824251A8, KickOffSegment_hook);                              // D3D_CDevice_KickOffSegment
WD_RENUT_HOOK(sub_82426050, BeginRingBig_hook);                                // D3D_CDevice_BeginRingBig
WD_RENUT_HOOK(sub_8242B888, RingBufferDeviceAllocate_hook);                    // D3D_RingBufferDeviceAllocate
WD_RENUT_HOOK(sub_8242C908, AllocateInlineData_hook);                          // D3D_CDevice_AllocateInlineData
WD_RENUT_HOOK(sub_824E0588, D3DDevice_SetRingBufferParameters_hook);           // D3DDevice_SetRingBufferParameters
WD_RENUT_HOOK(sub_82432F90, D3DDevice_Swap_hook);                              // D3DDevice_Swap
WD_RENUT_HOOK(sub_8242D8F0, BlockOnFence_hook);                                // D3D_CDevice_BlockOnFence
WD_RENUT_HOOK(sub_824DD378, CBlocker_Check_hook);                              // D3D_CBlocker_Check
WD_RENUT_HOOK(sub_824E0410, IsFencePending_hook);                              // D3DDevice_IsFencePending
WD_RENUT_HOOK_RAW(sub_82422D68) {  // D3DDevice_BeginCommandBuffer (r7 = pPersistTags, r8 = pTilingRects, r9 = TileCount)
  if (ctx.r4.u32 && ctx.r7.u32) {
    if (const auto *ptags = GuestPtr<const u8>(ctx.r7.u32)) {
      if (u8 *buf = GuestPtr<u8>(ctx.r4.u32))
        std::memcpy(buf + kBufferSetTags, ptags, 40);
    }
  }
  ctx.r3.u64 = D3DDevice_BeginCommandBuffer_hook(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                 ctx.r8.u32, ctx.r9.u32);
}
WD_RENUT_HOOK(sub_8242C430, D3DDevice_EndCommandBuffer_hook);                  // D3DDevice_EndCommandBuffer
WD_RENUT_HOOK(sub_824F45B8, D3DDevice_RunCommandBuffer_hook);                  // D3DDevice_RunCommandBuffer
WD_RENUT_HOOK_RAW(sub_8337D298) {  // CConfig::Load (apply CRenderConfig preset synchronously before CRenderer/ShadowMgr)
  const u32 cfg_va = ctx.r3.u32;
  {
    ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
    __imp__sub_8337D298(ctx, base);
  }
  OnWatchdogsConfigLoaded(base, cfg_va, "CConfig::Load");
}
WD_RENUT_HOOK_RAW(sub_8337BD58) {  // CConfig::Reload (re-apply CRenderConfig preset & locked shadow sizes synchronously)
  const u32 cfg_va = ctx.r3.u32;
  {
    ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
    __imp__sub_8337BD58(ctx, base);
  }
  OnWatchdogsConfigLoaded(base, cfg_va, "CConfig::Reload");
}
WD_RENUT_HOOK_RAW(sub_82ECD760) {  // CTrafficConfig::OnPostLoad (trim far ambient traffic/crowd before NbMaxResources forwarding)
  PatchWatchdogsTrafficConfig(base, ctx.r3.u32, "CTrafficConfig::OnPostLoad");
  ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
  __imp__sub_82ECD760(ctx, base);
}
WD_RENUT_HOOK_RAW(sub_835263D8) {  // GetCivilianOptimizationSettings (tighten distant NPC/cloth time-slicing)
  {
    ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
    __imp__sub_835263D8(ctx, base);
  }
  if (ctx.r3.u32)
    PatchWatchdogsCivilianOpt(base, ctx.r3.u32, "GetCivilianOpt");
}
WD_RENUT_HOOK_RAW(sub_834D12B8) {  // CFakeTrafficManager settings load (trim distant skyline fake traffic)
  const u32 mgr_va = ctx.r3.u32;
  {
    ::banjo::renut_gpu::PreservedNonVolatiles keep(ctx);
    __imp__sub_834D12B8(ctx, base);
  }
  PatchWatchdogsFakeTrafficSettings(base, mgr_va, "CFakeTrafficManager");
}
