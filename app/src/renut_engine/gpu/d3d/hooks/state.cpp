/**
 * @file    gpu/d3d/hooks/state.cpp
 * @brief   N&B's D3D state calls, hooked with the native ports (d3d_native.h).
 *
 * The render and sampler state setters are the ones N&B's state tables name
 * (D3D::InitializeApiState puts them into every device's dispatch table,
 * which the game's inline SetRenderState / SetSamplerState call through).
 * The rest are D3DDevice_Set* and the CDevice internals that write the ring.
 */
#include "renut_engine/gpu/ssasr_host50.h"  // ssasr-nx (2026-11-26, batch 4)
#include <rex/latched_switch.h>  // port 459
#include <cstring>

#include <rex/hook.h>

#include "renut_engine/gpu/banjo_renut_select.h"
#include <rex/types.h>

#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"  // blur-nx (2026-11-10, port 76; its key 213): OcclusionQueriesOn
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h"  // blur-nx (2026-11-10, port 76; its key 215): NoteSurfaceHeader
#include "renut_engine/gpu/backend/queued.h"  // dmc_devil-nx: FlushDeferredVertices (D3DDevice_EndIndexedVertices_hook)
// Port 395 (Gears-NX): real occlusion queries (renut_occlusion_real)
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/banjo_renut_record.h"  // record::ReportCounter
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/guest/command_buffers.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <plume_render_interface.h>
#if defined(PLUME_DEKO3D)
#include <plume_deko3d.h>
#endif
#include <algorithm>
#include <bit>
#include <chrono>

#include <rex/cvar.h>

// katamari-nx (2026-11-24, the collection screen's columns 2 and 4): the game's viewport and scissor calls as given,
// and what the device holds after each, for a short window.
REXCVAR_DEFINE_INT32(katamari_diag_viewport_log_s, 0, "Katamari/Debug",
                     "Diagnostic: this many seconds after the first SetViewport, log the next "
                     "katamari_diag_viewport_log_count SetViewport / SetScissorRect calls with their arguments and the "
                     "device's viewport and window scissor after each ([vplog]; 0 = off)");
REXCVAR_DEFINE_INT32(katamari_diag_viewport_log_count, 400, "Katamari/Debug",
                     "Diagnostic: how many calls katamari_diag_viewport_log_s logs");
// dmc_devil-nx (527367bb, its D3DDevice_EndVertices_hook; BUGLOG DMC-02): see D3DDevice_EndIndexedVertices_hook.
REXCVAR_DEFINE_BOOL(dmc_end_vertices_flush, true, "Banjo/Enhancements",
                    "dmc_devil-nx: the end of a Begin*Vertices draw (EndIndexedVertices, or XDK 21119's called "
                    "EndVertices, where a port binds the same body) queues the device's deferred draw at once, with "
                    "its vertices and indices as the game has written them, as an ordinary draw is queued at its call "
                    "(on the 360 the inline data is complete in the ring at End). Exact: the device's next hook "
                    "copied the same bytes. "
                    "Inert until a port binds the hook. false: the ring pointer restored only, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

using namespace renut::gpu;

namespace {

// Whether this call is in katamari_diag_viewport_log_s's window (game thread only): from that second for 15 s, calls
// that pass 'wanted' (the full-screen ones are thousands a frame), at most katamari_diag_viewport_log_count.
bool ViewportLogOn(bool wanted = true) {
  static std::atomic<int32_t> at_latch{-1};
  int32_t at = at_latch.load(std::memory_order_relaxed);
  if (at < 0) {
    at = REXCVAR_GET(katamari_diag_viewport_log_s);
    at_latch.store(at, std::memory_order_relaxed);
  }
  if (at <= 0) [[likely]]
    return false;
  static std::mutex vp_log_mutex;
  std::lock_guard<std::mutex> lock(vp_log_mutex);
  static auto start = std::chrono::steady_clock::time_point{};
  static int32_t left = -1;
  if (left < 0) {
    start = std::chrono::steady_clock::now();
    left = REXCVAR_GET(katamari_diag_viewport_log_count);
  }
  const auto since = std::chrono::steady_clock::now() - start;
  if (!wanted || left <= 0 || since < std::chrono::seconds(at) || since > std::chrono::seconds(at + 15))
    return false;
  --left;
  return true;
}

void ViewportLogAfter(const char *what, u32 device) {
  const native::Device d = native::DeviceAt(device);
  if (!d)
    return;
  const auto f = [&](u32 o) { return std::bit_cast<float>(d.W(o)); };
  const u32 tl = d.W(native::off::WindowScissorTL), br = d.W(native::off::WindowScissorBR);
  RGPU_INFO("[vplog]   after {}: viewport {} {} {} {} | scissor rect {} {} {} {} test {} | window {},{} - {},{} | "
            "vport x {} + {} y {} + {}",
            what, f(0x32E0), f(0x32E4), f(0x32E8), f(0x32EC), i32(d.W(0x32FC)), i32(d.W(0x3300)), i32(d.W(0x3304)),
            i32(d.W(0x3308)), d.W(0x3000), tl & 0x7FFF, (tl >> 16) & 0x7FFF, br & 0x7FFF, (br >> 16) & 0x7FFF,
            f(0x2908), f(0x290C), f(0x2910), f(0x2914));
}

template <u32 State>
void SetRenderStateHook(u32 device, u32 value) {
  const native::SetterHot &h = native::g_setter_hot;
  if (h.on ? h.fixed_states : ::ssasr::host50::On(11)) {
    native::SetRenderStateFixed<State>(native::DeviceAt(device), value);
    return;
  }
  native::SetRenderState(native::DeviceAt(device), State, value);
}

template <u32 State>
void SetSamplerStateHook(u32 device, u32 sampler, u32 value) {
  const native::SetterHot &h = native::g_setter_hot;
  if (h.on ? h.fixed_samplers : ::ssasr::host50::On(10)) {
    native::SetSamplerStateFixed<State>(native::DeviceAt(device), sampler, value);
    return;
  }
  native::SetSamplerState(native::DeviceAt(device), sampler, State, value);
}

template <u32 State>
u32 GetRenderStateHook(u32 device) {
  return native::GetRenderState(native::DeviceAt(device), State);
}

template <u32 State>
u32 GetSamplerStateHook(u32 device, u32 sampler) {
  return native::GetSamplerState(native::DeviceAt(device), sampler, State);
}

// The device's AddRef of a resource it hands out (D3DResource_AddRef,
// resource.cpp).
u32 AddRefResource(u32 resource) {
  return native::AddRefResource(resource);
}

// D3DSurface *GetRenderTarget(D3DDevice*, DWORD Index) [0x82636ED0]
u32 D3DDevice_GetRenderTarget_hook(u32 device, u32 index) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d && index < 4 ? d.W(native::off::RenderTargets + index * 4) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DSurface *GetDepthStencilSurface(D3DDevice*) [0x82636F10]
u32 D3DDevice_GetDepthStencilSurface_hook(u32 device) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d ? d.W(native::off::DepthStencil) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DVertexBuffer *GetStreamSource(D3DDevice*, UINT StreamNumber,
//     UINT *pOffsetInBytes, UINT *pStride) [0x82636E40]: the offset is the
// stream's fetch constant address less the buffer's.
u32 D3DDevice_GetStreamSource_hook(u32 device, u32 stream, mapped_u32 offset, mapped_u32 stride) {
  const native::Device d = native::DeviceAt(device);
  if (!d || stream >= 16)
    return 0;
  const u32 buffer = d.W(native::off::StreamSources + stream * 4);
  u32 bytes = 0;
  if (buffer) {
    const u32 fetch = d.W(native::off::TextureFetch + (95 - stream) * 8);
    bytes = fetch - native::GpuAddress(GuestPtr<const be_u32>(buffer)[6]);
    AddRefResource(buffer);
  }
  if (offset)
    *offset = bytes;
  if (stride)
    *stride = u32(d.B(native::off::StreamStrides + stream)) << 2;
  return buffer;
}

// void D3DDevice_GetViewport(D3DDevice*, D3DVIEWPORT9*) [0x82244B18]
void D3DDevice_GetViewport_hook(u32 device, mapped_u32 viewport) {
  const native::Device d = native::DeviceAt(device);
  if (!d || !viewport)
    return;
  for (u32 i = 0; i < 4; ++i)  // fctidz, the low word
    viewport[i] = u32(native::TruncateToI64(d.F(d3d::kDeviceOffsetViewport + i * 4)));  // dmc_devil-nx: d3d.h's (katamari-nx: 0x3170->0x3160)
  viewport[4] = d.W(d3d::kDeviceOffsetViewport + 16);  // min z, 0x3170 (katamari-nx: 0x3180->0x3170)
  viewport[5] = d.W(d3d::kDeviceOffsetViewport + 20);  // max z, 0x3174 (katamari-nx: 0x3184->0x3174)
}

// void D3DDevice_SetClipPlane(D3DDevice*, DWORD Index, const float *pPlane) [0x826370E8]
void D3DDevice_SetClipPlane_hook(u32 device, u32 index, mapped_u32 plane) {
  native::Device d = native::DeviceAt(device);
  if (!d || !plane || index >= 6)
    return;
  for (u32 i = 0; i < 4; ++i)
    d.SetW(0x2820 + index * 16 + i * 4, plane[i]);
  d.Dirty(4, u64(1) << (54 - index));
}

// void D3DDevice_SetVertexFetchConstant(D3DDevice*, UINT VertexFetchRegister,
//     D3DVertexBuffer*, UINT Offset) [0x82637138]: a vertex fetch slot of the
// 3 in a fetch constant, made a vertex fetch constant first.
void D3DDevice_SetVertexFetchConstant_hook(u32 device, u32 reg, u32 vertex_buffer, u32 offset) {
  native::Device d = native::DeviceAt(device);
  const auto *vb = vertex_buffer ? GuestPtr<const be_u32>(vertex_buffer) : nullptr;
  if (!d || !vb || reg > 0x5F)
    return;
  const u32 slot = (0x5F - reg) / 3;
  const u32 part = (0x5F - reg) - slot * 3;
  const u32 constant = native::off::TextureFetch + slot * 24;
  const u32 type = d.W(constant) & 3;
  if (type == 0 || type == 2)
    std::memset(d.bytes + constant, 0, 24);
  d.TouchRange(constant, 24);  // banjo-nx (2026-10-26, banjo_renut_tags)
  d.SetW(constant, native::Insert(d.W(constant), 1, 0, 2));
  d.Dirty(3, u64(1) << (31 - slot));
  d.SetW(constant + part * 8, native::GpuAddress(u32(vb[6]) + offset));
  d.SetW(constant + part * 8 + 4, native::Insert(u32(vb[7]) - offset, 1, 28, 2));
}

// The boolean and integer shader constants (D3DDevice_Set{Vertex,Pixel}
// ShaderConstant{B,I}): bits from 0x2780 (vertex) / 0x2790 (pixel), a word
// of x, y, z bytes each from 0x27A0 / 0x27E0.
void SetShaderConstantsB(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  // Port 710: gather bits per word and call SetW once per word.
  for (u32 i = 0; i < count;) {
    const u32 first = start & 31;
    const u32 n = std::min<u32>(32 - first, count - i);
    u32 mask = 0, bits = 0;
    for (u32 k = 0; k < n; ++k) {
      mask |= 1u << (first + k);
      bits |= (u32(data[i + k]) & 1) << (first + k);
    }
    const u32 word = base + (start >> 5) * 4;
    d.SetW(word, (d.W(word) & ~mask) | bits);
    i += n;
    start += n;
  }
  d.Dirty(4, u64(1) << 56);
}

void SetShaderConstantsI(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i) {
    const u32 x = u32(data[i * 4]) & 0xFF, y = u32(data[i * 4 + 1]) & 0xFF;
    const u32 z = u32(data[i * 4 + 2]) & 0xFF;
    d.SetW(base + (start + i) * 4, (z << 16) | (y << 8) | x);
  }
  d.Dirty(4, u64(1) << 56);
}

// void D3DDevice_SetVertexShaderConstantB(D3DDevice*, UINT StartRegister,
//     const BOOL*, UINT BoolCount) [0x821F0B40], and the others alike.
void D3DDevice_SetVertexShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2780, start, data, count);
}
void D3DDevice_SetPixelShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2790, start, data, count);
}
void D3DDevice_SetVertexShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27A0, start, data, count);
}
void D3DDevice_SetPixelShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27E0, start, data, count);
}

// void D3DDevice_EndIndexedVertices(D3DDevice*) [0x8263ED90]: the inline end
// of BeginIndexedVertices, back to the ring pointer it saved.
// dmc_devil-nx (527367bb): XDK 21119 ends both Begin*Vertices forms with a called D3DDevice_EndVertices (DmC's
// sub_8253A390, "D3DDevice_EndVertices / EndIndexedVertices"); a port at such an XDK binds this body there:
//   BANJO_RENUT_HOOK(sub_<its address>, D3DDevice_EndIndexedVertices_hook);
// The saved ring pointer is d3d.h's kDeviceOffsetVerticesRingEnd (0x3474 here, the literal before), the one
// BeginVertices / BeginIndexedVertices store, so a port's remap of d3d.h moves both.
void D3DDevice_EndIndexedVertices_hook(u32 device) {
  native::Device d = native::DeviceAt(device);
  if (d)
    d.SetW(native::off::Ring, d.W(d3d::kDeviceOffsetVerticesRingEnd));  // katamari-nx: 0x3484->0x3474
  // dmc_devil-nx (dmc_end_vertices_flush): the draw's data is complete here; queued now rather than at the device's
  // next hook (the same bytes: the game writes a Begin*Vertices draw's data only between Begin and End).
  static std::atomic<int8_t> flush_latch{0};  // port 459: latched without a guard
  const bool flush = ::rex::LatchedFlag(flush_latch, [&] { return bool(REXCVAR_GET(dmc_end_vertices_flush)); });
  if (flush && d)
    FlushDeferredVertices(device);
}

// void D3DDevice_SetTexture(D3DDevice*, DWORD Sampler, D3DBaseTexture*,
//     UINT64 PendingMask3) [0x821FE558]; the mask is the sampler's fetch
// constant bit, which the port derives from Sampler.
void D3DDevice_SetTexture_hook(u32 device, u32 sampler, u32 texture) {
  namespace h50 = ::ssasr::host50;
  if (h50::CensusOn()) [[unlikely]] {  // ssasr-nx (2026-11-26, batch 4 #50, #8): its time, and whether it changed anything
    const native::Device d = native::DeviceAt(device);
    const uint64_t before = d ? native::g_touch[d.slot].chunks : 0;
    if (d)
      native::g_touch[d.slot].chunks = 0;
    const uint64_t t0 = h50::Ticks();
    native::SetTexture(d, sampler, texture);
    h50::Add(h50::kTextureTicks, h50::Ticks() - t0);
    h50::Add(h50::kTextureCalls);
    if (d) {
      if (!native::g_touch[d.slot].chunks)
        h50::Add(h50::kTextureSame);
      native::g_touch[d.slot].chunks |= before;
    }
    return;
  }
  native::SetTexture(native::DeviceAt(device), sampler, texture);
}

// void D3DDevice_SetStreamSource(D3DDevice*, UINT StreamNumber, D3DVertexBuffer*,
//     UINT OffsetInBytes, UINT Stride, UINT64 PendingMask3) [0x821F9438]
void D3DDevice_SetStreamSource_hook(u32 device, u32 stream, u32 vertex_buffer, u32 offset,
                                    u32 stride) {
  namespace h50 = ::ssasr::host50;
  if (h50::CensusOn()) [[unlikely]] {  // ssasr-nx (2026-11-26, batch 4 #50, #12)
    const native::Device d = native::DeviceAt(device);
    const uint64_t before = d ? native::g_touch[d.slot].chunks : 0;
    if (d)
      native::g_touch[d.slot].chunks = 0;
    const uint64_t t0 = h50::Ticks();
    native::SetStreamSource(d, stream, vertex_buffer, offset, stride);
    h50::Add(h50::kStreamTicks, h50::Ticks() - t0);
    h50::Add(h50::kStreamCalls);
    if (d) {
      if (!native::g_touch[d.slot].chunks)
        h50::Add(h50::kStreamSame);
      native::g_touch[d.slot].chunks |= before;
    }
    return;
  }
  native::SetStreamSource(native::DeviceAt(device), stream, vertex_buffer, offset, stride);
}

// void D3DDevice_SetIndices(D3DDevice*, D3DIndexBuffer*) [0x821DE438]
void D3DDevice_SetIndices_hook(u32 device, u32 index_buffer) {
  native::SetIndices(native::DeviceAt(device), index_buffer);
}

// void D3DDevice_SetVertexDeclaration(D3DDevice*, D3DVertexDeclaration*) [0x821D5060]
void D3DDevice_SetVertexDeclaration_hook(u32 device, u32 declaration) {
  native::SetVertexDeclaration(native::DeviceAt(device), declaration);
}

// void D3DDevice_SetViewport(D3DDevice*, const D3DVIEWPORT9*) [0x821F2090]
void D3DDevice_SetViewport_hook(u32 device, u32 viewport) {
  static std::atomic<int8_t> vplog_latch{0};  // port 459: latched without a guard
  const bool vplog = ::rex::LatchedFlag(vplog_latch, [&] { return bool(REXCVAR_GET(katamari_diag_viewport_log_s) > 0); });
  const auto *v = vplog ? GuestPtr<const be_u32>(viewport) : nullptr;
  if (v && ViewportLogOn(u32(v[2]) <= 300 || u32(v[3]) <= 300)) [[unlikely]] {
      RGPU_INFO("[vplog] SetViewport(struct {:08X}): {} {} {} {} z {} {}", viewport, u32(v[0]), u32(v[1]), u32(v[2]),
                u32(v[3]), std::bit_cast<float>(u32(v[4])), std::bit_cast<float>(u32(v[5])));
    native::SetViewport(native::DeviceAt(device), viewport);
    ViewportLogAfter("SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), viewport);
}

// void D3D::SetViewport(D3DDevice*, float X, float Y, float Width, float Height,
//     float MinZ, float MaxZ) [0x821F2110]
void D3D_SetViewport_hook(u32 device, float x, float y, float width, float height, float min_z,
                          float max_z) {
  static std::atomic<int8_t> vplog_latch{0};  // port 459: latched without a guard
  const bool vplog = ::rex::LatchedFlag(vplog_latch, [&] { return bool(REXCVAR_GET(katamari_diag_viewport_log_s) > 0); });
  if (vplog && ViewportLogOn(width <= 300.0f || height <= 300.0f)) [[unlikely]] {
    RGPU_INFO("[vplog] D3D::SetViewport(floats): {} {} {} {} z {} {}", x, y, width, height, min_z, max_z);
    native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
    ViewportLogAfter("D3D::SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
}

// void D3DDevice_SetScissorRect(D3DDevice*, const RECT*) [0x821F2368]
void D3DDevice_SetScissorRect_hook(u32 device, mapped_u32 rect) {
  if (!rect)
    return;
  static std::atomic<int8_t> vplog_latch{0};  // port 459: latched without a guard
  const bool vplog = ::rex::LatchedFlag(vplog_latch, [&] { return bool(REXCVAR_GET(katamari_diag_viewport_log_s) > 0); });
  const bool log = vplog && ViewportLogOn(!(u32(rect[0]) == 0 && u32(rect[1]) == 0 &&
                                            ((u32(rect[2]) == 65535 && u32(rect[3]) == 65535) ||
                                             (u32(rect[2]) == 1280 && u32(rect[3]) == 720))));
  if (log) [[unlikely]]
    RGPU_INFO("[vplog] SetScissorRect: {} {} {} {}", i32(u32(rect[0])), i32(u32(rect[1])), i32(u32(rect[2])),
              i32(u32(rect[3])));
  native::SetScissorRect(native::DeviceAt(device), i32(u32(rect[0])), i32(u32(rect[1])),
                         i32(u32(rect[2])), i32(u32(rect[3])));
  if (log) [[unlikely]]
    ViewportLogAfter("SetScissorRect", device);
}

// void D3D::SetSurfaceClip(CDevice*, int, int, int, int) [0x821F2460]: the
// window scissor and per-tile clip packets, nothing else.
void D3D_SetSurfaceClip_hook(u32 /*device*/, u32, u32, u32, u32) {}

// void D3DDevice_SetRenderTarget(D3DDevice*, DWORD Index, D3DSurface*) [0x82248BD0]
void D3DDevice_SetRenderTarget_hook(u32 device, u32 index, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetRenderTarget(native::DeviceAt(device), index, surface);
}

// void D3DDevice_SetDepthStencilSurface(D3DDevice*, D3DSurface*) [0x82248FB0]
void D3DDevice_SetDepthStencilSurface_hook(u32 device, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetDepthStencilSurface(native::DeviceAt(device), surface);
}

// void D3D::SetSurfaceInfo(CDevice*, D3DSurface*) [0x82248F20]
void D3D_SetSurfaceInfo_hook(u32 device, u32 surface) {
  native::SetSurfaceInfo(native::DeviceAt(device), surface);
}

// void D3DDevice_SetPredication(D3DDevice*, DWORD PredicationMask) [0x821F9A48]
void D3DDevice_SetPredication_hook(u32 device, u32 mask) {
  native::SetPredication(native::DeviceAt(device), mask);
}

// void D3DDevice_SetCommandBufferPredication(D3DDevice*, DWORD TilePredication,
//     DWORD RunPredication) [0x826411C0]
void D3DDevice_SetCommandBufferPredication_hook(u32 device, u32 tile_predication,
                                                u32 run_predication) {
  native::SetCommandBufferPredication(native::DeviceAt(device), tile_predication,
                                      run_predication);
}

// void D3DDevice_SetShaderGPRAllocation(D3DDevice*, DWORD Flags,
//     DWORD VertexShaderCount, DWORD PixelShaderCount) [0x821EFD38]
void D3DDevice_SetShaderGPRAllocation_hook(u32 device, u32 flags, u32 vertex_count,
                                           u32 pixel_count) {
  native::SetShaderGPRAllocation(native::DeviceAt(device), flags, vertex_count, pixel_count);
}

// void D3D::CleanupGprAllocationSetup(CDevice*) [0x82637208]
void D3D_CleanupGprAllocationSetup_hook(u32 device) {
  native::CleanupGprAllocationSetup(native::DeviceAt(device));
}

// void D3DDevice_SetScreenExtentQueryMode(D3DDevice*, D3DSCREENEXTENTQUERYMODE)
// [0x826414C0]
void D3DDevice_SetScreenExtentQueryMode_hook(u32 device, u32 mode) {
  native::SetScreenExtentQueryMode(native::DeviceAt(device), mode);
}

// void D3DDevice_UnsetAll(D3DDevice*) [0x82634C10]
void D3DDevice_UnsetAll_hook(u32 device) {
  native::UnsetAll(native::DeviceAt(device));
}

// void D3D::ResetAllState(CDevice*, BOOL) [0x82255C98]
void D3D_ResetAllState_hook(u32 device, u32 /*skip_packets*/) {
  native::ResetAllState(native::DeviceAt(device));
}

// void D3D::InvalidateConstants(D3DDevice*) [0x82634B90]
void D3D_InvalidateConstants_hook(u32 device) {
  native::InvalidateConstants(native::DeviceAt(device));
}

// void D3DDevice_BlockUntilIdle(D3DDevice*) [0x82640010] (IDA: the second
// D3D::InvalidateConstants): waits for the device's current fence (N&B calls
// it before releasing a device).
void D3DDevice_BlockUntilIdle_hook(u32 device) {
  native::InvalidateConstantsAndWait(native::DeviceAt(device));
}

} // namespace

// blur-nx (2026-11-10/11, port 76; its key 213: blur_renut_occlusion_queries): D3DQuery_GetData's answer. Renut runs no
// GPU packets, so the counts an occlusion query waits for never come: under Renut, Issue(END) leaves the sample blocks
// as they were (zeros, then whatever the memory held) and GetData said "not ready" to every query for ever, so whatever
// a game hides by a query was never drawn (Blur's light glows, the tail lights' red glow). AnswerOcclusionQuery, called
// before the game's own GetData runs, writes into every block of an issued occlusion query what the reference's GPU
// writes at the ZPASS event (the SDK's command_processor.cpp, ExecutePacketType3_EVENT_WRITE_ZPD): the block zeroed,
// Total_A and ZPass_A = 1000 samples passed (little-endian, as the GPU writes them), and clears the issue's fence word,
// which GetData compares with the GPU's read pointer: the counts are in.
// The query object as XDK 2.0.11164's GetData reads it (blur-nx, sub_8224CD70; D3DQuery_Issue is sub_8224CAE8, the two
// functions holding the 0xFFFFFEED sentinel): type 9 (occlusion) at +4, issued (bit 0x40) in the byte at +20, the fence
// at +24, up to 30 sample-block pointers from +28 and their number at +148, 64-byte blocks (END counts at +0, BEGIN at
// +32). A game at another XDK checks its own GetData against this before it registers it.
// Not hooked in the base: Beautiful Katamari's XDK 2.0.5632 image links no D3DQuery_Issue / GetData (no instruction or
// data word of it holds 0xFFFFFEED). A game whose image has GetData adds RENUT_D3DQUERY_GETDATA_HOOK(sub_<address>) to
// the hook list below (or calls AnswerOcclusionQuery from a GetData hook of its own), and runs post-codegen again
// (tools/post_codegen.py: direct_calls.py --redo) so GetData's callers go through the hooked entry.
namespace renut::gpu::native {
namespace {
constexpr u32 kQueryFakeSamples = 1000;  // the SDK's query_occlusion_fake_sample_count
u32 QueryBe(const u8 *p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | u32(p[3]); }
void QueryLe(u8 *p, u32 v) {
  p[0] = u8(v);
  p[1] = u8(v >> 8);
  p[2] = u8(v >> 16);
  p[3] = u8(v >> 24);
}
}  // namespace

// blur-nx (2026-11-11, port 76; its key 213): a query block's physical address as the game's GetData forms it from a
// pointer at query +28: (p & 0x1FFFFFFF) + (((p >> 20) + 0x200) & 0x1000), read through the 0xC0000000 mapping. A
// pointer in the 0xE0000000 range (Blur's blocks: E6D8DFC0) is a page further on (the console's 4 KB offset of that
// range). Answers written at the pointer's own page were never read: GetData read the sentinel there and said not ready.
u32 QueryBlockPhysical(u32 p) { return (p & 0x1FFFFFFFu) + ((((p >> 20) + 0x200u) & 0x1000u)); }

// Port 395 (Gears-NX, StevensND/Gears-NX 1.0.0, 2026-11-20; renut_occlusion_real, off): real occlusion queries. A game
// that culls by occlusion queries (Gears' UE3 culls nearly everything it draws by them) read "1000 samples passed" for
// every one, so nothing behind a wall was ever culled. With this on (deko3d), the game's D3DQuery_Issue (a port's
// RENUT_D3DQUERY_ISSUE_HOOK) puts a samples-passed report of the GPU (DkCounter_SamplesPassed) into the render
// thread's stream at BEGIN and END, in order with the draws, into a ring of report pairs; AnswerOcclusionQuery (the
// port's RENUT_D3DQUERY_GETDATA_HOOK, blur_renut_occlusion_queries on) answers END minus BEGIN once the GPU has written
// both (each report's timestamp word, zeroed when its pair is handed out, no longer 0), and 1000 until then, as before:
// never a wait (UE3 spins on GetData until it is ready, so a query the GPU has not run yet reads visible instead of
// stalling the game on the GPU). Gears' console: 442,000 -> 317,000-335,000 draws a 10 s, GPU 28.5 -> 24.1 ms, render
// thread 23.2 -> 16.4 ms, 23 -> 26-27 fps; a picture change only in that culled primitives are not drawn, as on the 360.
// The query object's layout (the type at +4, the issued state, the fence, the blocks and their count) is the XDK's:
// this file's is Blur's XDK; Gears' 2.0.3529 had to change AnswerOcclusionQuery's offsets (its docs/gears-notes.md).
REXCVAR_DEFINE_BOOL(renut_occlusion_real, false, "Banjo/Renut",
                    "deko3d, with blur_renut_occlusion_queries and a port's D3DQuery_Issue and GetData hooks: occlusion "
                    "queries answered with the GPU's real count of samples passed when it is in by the time the game "
                    "asks (visible until then): primitives behind walls culled as on the 360 (Gears-NX: 23 -> 26-27 "
                    "fps). false: every query reads 1000 samples passed, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {
// Wave 44 (NFSMW 2-0013/14): direct cntpct_el0 tick read on Switch (19.2 MHz -> 625/12 ns/tick) instead of
// steady_clock::now() syscall on every occlusion BEGIN and pending poll (~2.4k-6k calls per 10 s).
inline uint64_t OcclusionNowNs() {
#if defined(__aarch64__) && defined(PLUME_DEKO3D)
  uint64_t ticks;
  __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
  return (ticks * 625ull) / 12ull;
#else
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
#endif
}
constexpr u32 kOcclusionPairs = 8192;  // Wave 35: 8192 pairs so in-flight GPU bursts never wrap before readback
std::unique_ptr<plume::RenderQueryPool> g_occlusion_pool;           // render thread
std::atomic<const volatile uint64_t *> g_occlusion_words{nullptr};  // its memory (CPU uncached), 2 words a report
std::atomic<bool> g_occlusion_pool_asked{false};
std::mutex g_occlusion_mutex;
struct OcclusionPair {
  u32 pair = 0;
  bool ended = false;
  uint64_t seq = 0;  // monotonic issue sequence; detects ring wrap before reading stale reports
  // pgr3-nx (2026-12-01, OcclusionLatest): the ended pairs this query object had before, newest first. A game that
  // issues the same query every frame and reads it before issuing it again (PGR3's sun glare) would never find its
  // newest pair in: under Renut the render thread and the GPU run a frame or two behind the game.
  u32 older[3] = {};
  u32 older_count = 0;
  uint64_t begun_ns = 0;  // pgr3-nx: when the newest pair's BEGIN was issued (steady clock), for OcclusionLatest
};
std::unordered_map<u32, OcclusionPair> g_occlusion_queries;  // by query object; g_occlusion_mutex
uint64_t g_occlusion_next = 0;
std::atomic<uint64_t> g_occlusion_counts[4];  // answered with a count above 0, with 0, not in yet, without a pair
// pgr3-nx (2026-12-01): host samples per guest sample of each pair's draws (the render thread's
// g_occlusion_draw_ratio at its END; 0: no draw between, taken as 1).
std::atomic<float> g_occlusion_ratio[kOcclusionPairs];
}  // namespace
bool g_occlusion_query_open = false;  // render thread: between a BEGIN and its END (draw.cpp keeps such draws)
float g_occlusion_draw_ratio = 0.0f;  // render thread: render/draw.cpp's BindTargets, inside a query (pgr3-nx)

bool RealOcclusionOn() {
#if defined(PLUME_DEKO3D)
  static std::atomic<int8_t> on_latch{-1};
  int8_t on = on_latch.load(std::memory_order_relaxed);
  if (on < 0) {
    on = (REXCVAR_GET(renut_occlusion_real) && IsDeko3D() && banjo::renut_gpu::OcclusionQueriesOn()) ? 1 : 0;
    on_latch.store(on, std::memory_order_relaxed);
  }
  return on != 0;
#else
  return false;
#endif
}

namespace {
void OcclusionReportLocked(u32 index) {
#if defined(PLUME_DEKO3D)
  VideoState &s = State();
  // Through the record wrapper: with the deko3d command stage (port 251) the list is the stage's proxy (plume's own call
  // on it aborted deko3d at the first query in Gears-NX).
  if (s.command_list && g_occlusion_pool)
    banjo::renut_gpu::record::ReportCounter(s.command_list, g_occlusion_pool.get(), index, 2);  // DkCounter_SamplesPassed
#else
  (void)index;
#endif
}
}  // namespace

// D3DQuery_Issue(query, flags), on the game's thread, after the game's own: BEGIN (flags bit 2) hands the query a pair
// and queues its first report, END (bit 1) its second; the draws between went into the stream in between (the deferred
// Begin*Vertices ones are flushed first).
void NoteOcclusionIssue(u32 query, u32 flags) {
  if (!RealOcclusionOn())
    return;
  const u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(flags & 3))
    return;
  const u32 device_va = QueryBe(q);
  if (IsRecordingCommandBuffer(device_va))
    return;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  if (!words) {
    if (!g_occlusion_pool_asked.exchange(true)) {
      render_thread::Queue([] {
        VideoState &s = State();
        g_occlusion_pool = s.device ? s.device->createQueryPool(kOcclusionPairs * 2) : nullptr;
#if defined(PLUME_DEKO3D)
        if (g_occlusion_pool)
          g_occlusion_words.store(plume::Deko3DQueryPoolWords(g_occlusion_pool.get()), std::memory_order_release);
#endif
        RGPU_INFO("[renut] occlusion queries: a ring of {} report pairs {} (renut_occlusion_real)", kOcclusionPairs,
                  g_occlusion_pool ? "made" : "NOT made");
      });
    }
    return;
  }
  FlushDeferredVertices(device_va);
  u32 index;
  {
    std::lock_guard lock(g_occlusion_mutex);
    if (flags & 2) {  // BEGIN
      const uint64_t seq = g_occlusion_next++;
      const u32 pair = u32(seq % kOcclusionPairs);
      auto *w = const_cast<uint64_t *>(words) + size_t(pair) * 4;  // both reports' value and timestamp words
      w[0] = w[1] = w[2] = w[3] = 0;
      OcclusionPair next{pair, false, seq};
      next.begun_ns = OcclusionNowNs();
      // pgr3-nx (2026-12-01): the query's earlier pairs kept, newest first (OcclusionLatest); OcclusionSamples (Gears)
      // reads only the newest, as before.
      if (const auto it = g_occlusion_queries.find(query); it != g_occlusion_queries.end()) {
        const OcclusionPair &was = it->second;
        if (was.ended)
          next.older[next.older_count++] = was.pair;
        for (u32 i = 0; i < was.older_count && next.older_count < 3; ++i)
          next.older[next.older_count++] = was.older[i];
      }
      g_occlusion_queries[query] = next;
      index = pair * 2;
    } else {  // END
      const auto it = g_occlusion_queries.find(query);
      if (it == g_occlusion_queries.end() || it->second.ended)
        return;
      it->second.ended = true;
      index = it->second.pair * 2 + 1;
    }
  }
  const bool begin = (flags & 2) != 0;
  render_thread::Queue([index, begin] {
    OcclusionReportLocked(index);
    // pgr3-nx (2026-12-01): the units of the pair's count, from the targets its draws went to (BindTargets).
    if (begin)
      g_occlusion_draw_ratio = 0.0f;
    else
      g_occlusion_ratio[index / 2].store(g_occlusion_draw_ratio, std::memory_order_release);
    g_occlusion_query_open = begin;
  });
}

// pgr3-nx (2026-12-01, the user: "please fix the sun glare"; renut_occlusion_real): the newest of a query object's
// pairs (its last BEGIN / END, then up to three before it) that the GPU has written both reports of, its count in
// guest samples (divided by g_occlusion_ratio: the render scale squared and the host's samples per pixel over the
// guest's). Unlike OcclusionSamples (Gears: the newest pair or visible), a game reading a query each frame before it
// issues it again gets a count a frame or two old.
// The answer (d3d_native.h OcclusionAnswer): kOcclusionIn with the count; kOcclusionPending while the query was issued
// under a second ago and no pair is in (a GetData hook answers "not ready", S_FALSE, as the console's D3D does while its
// GPU has not written the counts); kOcclusionNever for a query never issued (the console's GetData then sums blocks
// holding no counts: S_OK, 0 samples; PGR3's glare issues a query only after a GetData that said S_OK, so answering
// S_FALSE there stopped every glare query for good: Ryujinx run ryuglare4); kOcclusionStale when it has been pending
// for a second (a GPU that writes no reports: the hook answers as without real queries); kOcclusionOff.
int OcclusionLatest(u32 query, u32 &samples) {
  if (!RealOcclusionOn())
    return kOcclusionOff;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  if (!words)
    return kOcclusionNever;  // the pool is being made: its first query is issued after this answer
  u32 pairs[4];
  u32 count = 0;
  bool known = false;
  uint64_t begun_ns = 0;
  {
    std::lock_guard lock(g_occlusion_mutex);
    const auto it = g_occlusion_queries.find(query);
    if (it != g_occlusion_queries.end()) {
      known = true;
      begun_ns = it->second.begun_ns;
      if (it->second.ended)
        pairs[count++] = it->second.pair;
      for (u32 i = 0; i < it->second.older_count; ++i)
        pairs[count++] = it->second.older[i];
    }
  }
  bool in = false;
  for (u32 i = 0; i < count && !in; ++i) {
    const volatile uint64_t *w = words + size_t(pairs[i]) * 4;
    if (!w[1] || !w[3])
      continue;
    const uint64_t a = w[0], b = w[2];
    if (b < a)
      continue;
    float ratio = g_occlusion_ratio[pairs[i]].load(std::memory_order_acquire);
    if (!(ratio > 0.0f))
      ratio = 1.0f;
    samples = u32(std::min(double(b - a) / double(ratio) + 0.5, double(0xFFFFFFFFu)));
    g_occlusion_counts[samples ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
    in = true;
  }
  int answer = kOcclusionIn;
  if (!in) {
    const uint64_t now_ns = OcclusionNowNs();
    answer = !known ? kOcclusionNever : now_ns - begun_ns < 1'000'000'000ull ? kOcclusionPending : kOcclusionStale;
    g_occlusion_counts[answer == kOcclusionPending ? 2 : 3].fetch_add(1, std::memory_order_relaxed);
  }
  static std::atomic<uint32_t> calls{0};
  const uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 4 || n % 2000 == 0)
    RGPU_INFO("[renut] occlusion queries (renut_occlusion_real, OcclusionLatest), so far: {} with the GPU's count ({} "
              "of them 0 samples), {} not in yet, {} never issued or stale; this one {:08X}: {}",
              g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
              g_occlusion_counts[2].load(), g_occlusion_counts[3].load(), query,
              in ? fmt::format("{} samples", samples)
                 : std::string(answer == kOcclusionPending ? "not in yet"
                               : answer == kOcclusionNever ? "never issued" : "stale"));
  return answer;
}

// The samples GetData reads for an issued query: the GPU's count once both reports are in, else the fallback.
u32 OcclusionSamples(u32 query, u32 fallback) {
  if (!RealOcclusionOn())
    return fallback;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  u32 pair = 0;
  bool have = false;
  {
    std::lock_guard lock(g_occlusion_mutex);
    const auto it = g_occlusion_queries.find(query);
    if (it != g_occlusion_queries.end() && it->second.ended) {
      pair = it->second.pair;
      have = true;
    }
  }
  u32 samples = fallback;
  if (!have || !words) {
    g_occlusion_counts[3].fetch_add(1, std::memory_order_relaxed);
  } else {
    const volatile uint64_t *w = words + size_t(pair) * 4;
    if (w[1] && w[3]) {
      const uint64_t a = w[0], b = w[2];
      samples = b >= a ? u32(std::min<uint64_t>(b - a, 0xFFFFFFFFull)) : fallback;
      g_occlusion_counts[samples ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
    } else {
      g_occlusion_counts[2].fetch_add(1, std::memory_order_relaxed);
    }
  }
  static std::atomic<uint32_t> calls{0};
  if ((calls.fetch_add(1, std::memory_order_relaxed) + 1) % 5000 == 0)
    RGPU_INFO("[renut] occlusion queries (renut_occlusion_real), so far: {} answered with the GPU's count ({} of them 0 "
              "samples: culled), {} not in yet (visible), {} without a pair (visible)",
              g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
              g_occlusion_counts[2].load(), g_occlusion_counts[3].load());
  return samples;
}

bool AnswerOcclusionQuery(u32 query) {
  if (!banjo::renut_gpu::OcclusionQueriesOn())
    return false;
  u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(q[20] & 0x40))
    return false;
  const u32 blocks = std::min<u32>(QueryBe(q + 148), 30);
  // Port 395 (Gears-NX): the GPU's count in the first block and 0 in the rest with renut_occlusion_real; off, 1000 in
  // every block, as before.
  const bool real = RealOcclusionOn();
  u32 samples = real ? OcclusionSamples(query, kQueryFakeSamples) : kQueryFakeSamples;
  bool answered = false;
  for (u32 i = 0; i < blocks; ++i) {
    const u32 pointer = QueryBe(q + 28 + 4 * i);
    if (!pointer)
      continue;
    // Every issued query, not only blocks holding the sentinel (under Renut they hold zeros or leftover memory): the
    // reference's answer for every query is 1000 passed.
    u8 *block = GuestPhysicalPtr<u8>(QueryBlockPhysical(pointer));
    std::memset(block, 0, 64);
    QueryLe(block + 0, samples);   // Total_A
    QueryLe(block + 16, samples);  // ZPass_A
    if (real)
      samples = 0;  // port 395: the later blocks add nothing (the count is the first block's)
    answered = true;
  }
  if (answered) {
    std::memset(q + 24, 0, 4);
    static uint32_t logged = 0;
    if (logged++ < 4)
      RGPU_INFO("[renut] occlusion query {:08X}: {} block(s) answered with {} samples passed, as the reference's GPU "
                "does (blur_renut_occlusion_queries)", query, blocks, kQueryFakeSamples);
  }
  return answered;
}

// Watch Dogs TU4 (Wave 35): poll real deko3d occlusion query reports without prematurely answering S_OK + 1000
// while the render thread and GPU are 1-2 frames behind. Watch Dogs's caller (sub_836D3308) explicitly handles
// S_FALSE (1) by retaining previous visibility and polling next frame when waitFlag == 0, and loops when
// waitFlag != 0 (caught immediately by the tight-spin guard so it can never stall or deadlock).
// Returns true if the GetData hook should return S_FALSE (1) immediately; false to call original GetData.
bool PollWatchdogsOcclusionQuery(u32 query) {
  if (!banjo::renut_gpu::OcclusionQueriesOn())
    return false;
  u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(q[20] & 0x40))
    return false;
  if (!RealOcclusionOn()) {
    AnswerOcclusionQuery(query);
    return false;
  }
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  u32 pair = 0;
  uint64_t seq = 0, next_seq = 0, begun_ns = 0;
  bool known = false, ended = false;
  {
    std::lock_guard lock(g_occlusion_mutex);
    next_seq = g_occlusion_next;
    if (const auto it = g_occlusion_queries.find(query); it != g_occlusion_queries.end()) {
      known = true;
      ended = it->second.ended;
      pair = it->second.pair;
      seq = it->second.seq;
      begun_ns = it->second.begun_ns;
    }
  }
  const bool fresh = known && words && (next_seq - seq) < kOcclusionPairs;
  bool have_gpu = false;
  u32 samples = kQueryFakeSamples;
  if (fresh && ended) {
    const volatile uint64_t *w = words + size_t(pair) * 4;
    if (w[1] && w[3]) {
      std::atomic_thread_fence(std::memory_order_acquire);
      const uint64_t a = w[0], b = w[2];
      if (b >= a) {
        float ratio = g_occlusion_ratio[pair].load(std::memory_order_acquire);
        if (!(ratio > 0.0f))
          ratio = 1.0f;
        samples = (b == a) ? 0u : u32(std::min(std::max(1.0, double(b - a) / double(ratio) + 0.5), double(0xFFFFFFFFu)));
        g_occlusion_counts[samples ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
        have_gpu = true;
      }
    }
  }
  static std::atomic<uint32_t> wd_calls{0};
  const uint32_t call_n = wd_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (!have_gpu && fresh) {
    const uint64_t now_ns = OcclusionNowNs();
    if (now_ns - begun_ns < 1'000'000'000ull) {
      thread_local u32 last_pending_q = 0;
      thread_local uint64_t last_pending_ns = 0;
      const bool tight_spin = (last_pending_q == query) && (now_ns - last_pending_ns < 1'000'000ull);
      if (!tight_spin) {
        last_pending_q = query;
        last_pending_ns = now_ns;
        g_occlusion_counts[2].fetch_add(1, std::memory_order_relaxed);
        if (call_n % 5000 == 0)
          RGPU_INFO("[renut] occlusion queries (renut_occlusion_real, poll), so far: {} answered with GPU count "
                    "({} culled), {} pending (S_FALSE), {} fallback (visible)",
                    g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
                    g_occlusion_counts[2].load(), g_occlusion_counts[3].load());
        return true;  // S_FALSE: keep previous visibility & poll again next frame
      }
    }
  }
  if (!have_gpu)
    g_occlusion_counts[3].fetch_add(1, std::memory_order_relaxed);
  if (call_n % 5000 == 0)
    RGPU_INFO("[renut] occlusion queries (renut_occlusion_real, poll), so far: {} answered with GPU count "
              "({} culled), {} pending (S_FALSE), {} fallback (visible)",
              g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
              g_occlusion_counts[2].load(), g_occlusion_counts[3].load());
  const u32 blocks = std::min<u32>(QueryBe(q + 148), 30);
  u32 write_samples = samples;
  bool answered = false;
  for (u32 i = 0; i < blocks; ++i) {
    const u32 pointer = QueryBe(q + 28 + 4 * i);
    if (!pointer)
      continue;
    u8 *block = GuestPhysicalPtr<u8>(QueryBlockPhysical(pointer));
    std::memset(block, 0, 64);
    QueryLe(block + 0, write_samples);   // Total_A
    QueryLe(block + 16, write_samples);  // ZPass_A
    write_samples = 0;
    answered = true;
  }
  if (answered) {
    std::memset(q + 24, 0, 4);
    static uint32_t logged = 0;
    if (logged++ < 4)
      RGPU_INFO("[renut] occlusion query {:08X}: {} block(s) answered with {} samples passed ({})", query, blocks,
                samples, have_gpu ? "GPU" : "fallback");
  }
  return false;
}
}  // namespace renut::gpu::native

// blur-nx (2026-11-10/11, port 76; its key 213): D3DQuery_GetData(query, data, size, flags) at the game's own address:
// the answer above, then the game's GetData (its __imp__), whose result the game gets. Under the emulated renderer the
// game's GetData alone (BANJO_RENUT_HOOK). One line in the hook list: RENUT_D3DQUERY_GETDATA_HOOK(sub_8224CD70);
// (blur-nx's address; the base registers none, see AnswerOcclusionQuery).
// ---------------------------------------------------------------------------
// Watch Dogs TU4 D3D state, shader, constant, stream & texture hooks (XDK 21256)
// ---------------------------------------------------------------------------

namespace {

constexpr u32 kWdVertexFOffset =
    u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, VertexShaderF));
constexpr u32 kWdPixelFOffset =
    u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, PixelShaderF));
static_assert(kWdVertexFOffset == 0x780 && kWdPixelFOffset == 0x1780);

void SetWdShaderConstantF(u32 device_va, u32 start, u32 data_va, u32 count, u64 pending_mask, bool pixel) {
  auto *dev = GuestPtr<d3d::Device>(device_va);
  if (!dev)
    return;
  const u32 pending_word = pixel ? 1u : 0u;
  const u64 cur_pending = u64(dev->m_Pending[pending_word]);
  if (count && start < 256 && count <= 256 - start) {
    if (const u8 *src = GuestPtr<const u8>(data_va)) {
      const u32 base_off = pixel ? kWdPixelFOffset : kWdVertexFOffset;
      u8 *dst = reinterpret_cast<u8 *>(dev) + base_off + start * 16u;
      if ((cur_pending & pending_mask) == pending_mask) {
        std::memcpy(dst, src, count * 16u);
        return;
      }
      if (u32(*reinterpret_cast<const be_u32 *>(reinterpret_cast<const u8 *>(dev) + d3d::kDeviceOffsetCommandBuffer)) ==
          0u) {
        // Immediate device: only mark groups whose bytes actually changed so snapshot deltas and render-thread
        // constant comparisons skip unchanged registers.
        u64 changed_mask = 0;
        u32 i = 0;
#if defined(__aarch64__)
        while (i < count && ((start + i) & 3u) != 0u) {
          uint64_t a[2], b[2];
          std::memcpy(a, dst + i * 16u, 16);
          std::memcpy(b, src + i * 16u, 16);
          if ((a[0] ^ b[0]) | (a[1] ^ b[1])) {
            std::memcpy(dst + i * 16u, b, 16);
            changed_mask |= uint64_t(1) << (63u - ((start + i) >> 2));
          }
          ++i;
        }
        for (; i + 4u <= count; i += 4u) {
          const u32 off = i * 16u;
          const uint8x16_t s0 = vld1q_u8(src + off), s1 = vld1q_u8(src + off + 16u);
          const uint8x16_t s2 = vld1q_u8(src + off + 32u), s3 = vld1q_u8(src + off + 48u);
          const uint8x16_t d0 = veorq_u8(s0, vld1q_u8(dst + off));
          const uint8x16_t d1 = veorq_u8(s1, vld1q_u8(dst + off + 16u));
          const uint8x16_t d2 = veorq_u8(s2, vld1q_u8(dst + off + 32u));
          const uint8x16_t d3 = veorq_u8(s3, vld1q_u8(dst + off + 48u));
          if (vmaxvq_u32(vreinterpretq_u32_u8(vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3)))) != 0u) {
            vst1q_u8(dst + off, s0);
            vst1q_u8(dst + off + 16u, s1);
            vst1q_u8(dst + off + 32u, s2);
            vst1q_u8(dst + off + 48u, s3);
            changed_mask |= uint64_t(1) << (63u - ((start + i) >> 2));
          }
        }
#endif
        for (; i < count; ++i) {
          uint64_t a[2], b[2];
          std::memcpy(a, dst + i * 16u, 16);
          std::memcpy(b, src + i * 16u, 16);
          if ((a[0] ^ b[0]) | (a[1] ^ b[1])) {
            std::memcpy(dst + i * 16u, b, 16);
            changed_mask |= uint64_t(1) << (63u - ((start + i) >> 2));
          }
        }
        if (changed_mask)
          dev->m_Pending[pending_word] = cur_pending | (changed_mask & pending_mask);
        return;
      }
      std::memcpy(dst, src, count * 16u);
    }
  }
  dev->m_Pending[pending_word] = cur_pending | pending_mask;
}

void ApplyWdShaderConstants(native::Device device, bool pixel, const u8 *table) {
  if (!table)
    return;
  // Do NOT clear m_Pending[0..1] for float_clear: Renut relies on m_Pending[0..1] to sync
  // device->m_Constants into g_delta_device, and PushFloatConstants overlays shader literals
  // independently from ShaderCacheEntry (matching d3d_native_state.cpp SetVertex/PixelShader).
  // Clearing m_Pending[0..1] here dropped live float-constant updates and locked them stale under
  // SetWdShaderConstantF's changed_mask check.
  (void)pixel;
  if (u64(*reinterpret_cast<const be_u64 *>(table + 8)) != 0)
    device.Dirty(4, u64(1) << 56);
  const u32 size = u32(*reinterpret_cast<const be_u32 *>(table + 16));
  const u8 *p = table + 20;
  const u8 *const end = p + size;
  while (p < end) {
    const u16 count = u16(*reinterpret_cast<const be_u16 *>(p + 2));
    p += 4;
    if (count == 0)
      break;
    p += 4;
  }
  while (p < end) {
    const u16 off = u16(*reinterpret_cast<const be_u16 *>(p));
    const u16 count = u16(*reinterpret_cast<const be_u16 *>(p + 2));
    p += 4;
    if (count == 0)
      break;
    const u32 bytes = u32(count) * 4u;
    const u32 dst_off = native::off::TextureFetch + off;
    std::memcpy(device.bytes + dst_off, p, bytes);
    device.TouchRange(dst_off, bytes);
    p += bytes;
  }
  while (p < end) {
    const u16 off = u16(*reinterpret_cast<const be_u16 *>(p));
    const u16 count = u16(*reinterpret_cast<const be_u16 *>(p + 2));
    p += 4;
    if (count == 0)
      break;
    u32 dst_off = native::off::TextureFetch + off;
    for (u16 i = 0; i < count; ++i) {
      const u32 mask = u32(*reinterpret_cast<const be_u32 *>(p));
      const u32 bits = u32(*reinterpret_cast<const be_u32 *>(p + 4));
      device.SetW(dst_off, (device.W(dst_off) & mask) | bits);
      dst_off += 4;
      p += 8;
    }
  }
}

void WdSetTexture_hook(u32 device, u32 sampler, u32 texture) {
  native::Device d = native::DeviceAt(device);
  native::SetTexture(d, sampler, texture);
  if (!texture && d && sampler < d3d::kTextureFetchSlots) {
    const u32 fetch0 = native::off::TextureFetch + sampler * 24u;
    d.SetW(fetch0, d.W(fetch0) & ~3u);
  }
}

void WdSetVertexShader_hook(u32 device_va, u32 shader_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  if (shader_va)
    d.Dirty(2, 0x80000ULL);
  if (const u32 previous = d.W(d3d::kDeviceOffsetVertexShader))
    native::TagResourceFence(d, previous, false);
  d.SetW(d3d::kDeviceOffsetVertexShader, shader_va);
  d.SetB(native::off::Flags2, d.B(native::off::Flags2) & 0x7Fu);
  if (shader_va && shader_va + 872u != 0) {
    if (const auto *off_ptr = GuestPtr<const be_u32>(shader_va + 892u)) {
      if (const u32 rel = u32(*off_ptr))
        ApplyWdShaderConstants(d, false, GuestPtr<const u8>(shader_va + 872u + rel));
    }
  }
}

void WdSetPixelShader_hook(u32 device_va, u32 shader_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  if (const u32 previous = d.W(d3d::kDeviceOffsetPixelShader))
    native::TagResourceFence(d, previous, false);
  d.SetW(d3d::kDeviceOffsetPixelShader, shader_va);
  d.Dirty(2, 0x120000ULL);
  if (shader_va) {
    if (const auto *off_ptr = GuestPtr<const be_u32>(shader_va + 60u)) {
      if (const u32 rel = u32(*off_ptr))
        ApplyWdShaderConstants(d, true, GuestPtr<const u8>(shader_va + 40u + rel));
    }
  }
}

}  // namespace

// void D3DDevice_SetVertexShaderConstantF(D3DDevice*, UINT, const float*, UINT, UINT64) [sub_824D6C40]
WD_RENUT_HOOK_RAW(sub_824E6B40) {
  SetWdShaderConstantF(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u64, false);
}

// void D3DDevice_SetPixelShaderConstantF(D3DDevice*, UINT, const float*, UINT, UINT64) [sub_824D6D18]
WD_RENUT_HOOK_RAW(sub_824E6C18) {
  SetWdShaderConstantF(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u64, true);
}

WD_RENUT_HOOK_RAW(sub_82422C10) {
  native::SetIndices(native::DeviceAt(ctx.r3.u32), ctx.r4.u32);
}
WD_RENUT_HOOK_RAW(sub_824245B8) {
  D3DDevice_SetStreamSource_hook(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}
WD_RENUT_HOOK_RAW(sub_82433D18) {
  WdSetPixelShader_hook(ctx.r3.u32, ctx.r4.u32);
}
WD_RENUT_HOOK_RAW(sub_824337F0) {
  WdSetVertexShader_hook(ctx.r3.u32, ctx.r4.u32);
}
WD_RENUT_HOOK_RAW(sub_824247E8) {
  WdSetTexture_hook(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
WD_RENUT_HOOK_RAW(sub_824220F8) {
  native::SetVertexDeclaration(native::DeviceAt(ctx.r3.u32), ctx.r4.u32);
}
WD_RENUT_HOOK_RAW(sub_824336F8) {
  native::SetPredication(native::DeviceAt(ctx.r3.u32), ctx.r4.u32);
}
WD_RENUT_HOOK_RAW(sub_824F3598) {
  native::SetCommandBufferPredication(native::DeviceAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

#define WD_RENUT_HOOK_RS(subroutine, state_idx) \
  WD_RENUT_HOOK_RAW(subroutine) { SetRenderStateHook<state_idx>(ctx.r3.u32, ctx.r4.u32); }

#define WD_RENUT_HOOK_SS(subroutine, state_idx) \
  WD_RENUT_HOOK_RAW(subroutine) { SetSamplerStateHook<state_idx>(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32); }

// Watch Dogs TU4 render state setters (0x84082708, indices 10-100).
WD_RENUT_HOOK_RS(sub_824220A0, 10);
WD_RENUT_HOOK_RS(sub_82433A30, 11);
WD_RENUT_HOOK_RS(sub_824220D8, 12);
WD_RENUT_HOOK_RS(sub_82433BF8, 13);
WD_RENUT_HOOK_RS(sub_8242B248, 14);
WD_RENUT_HOOK_RS(sub_824E3828, 15);
WD_RENUT_HOOK_RS(sub_824E3BB8, 16);
WD_RENUT_HOOK_RS(sub_824E3C88, 17);
WD_RENUT_HOOK_RS(sub_824E3948, 18);
WD_RENUT_HOOK_RS(sub_824E39D8, 19);
WD_RENUT_HOOK_RS(sub_824E38B8, 20);
WD_RENUT_HOOK_RS(sub_824E3AD8, 21);
WD_RENUT_HOOK_RS(sub_824E3B48, 22);
WD_RENUT_HOOK_RS(sub_824E3A68, 23);
WD_RENUT_HOOK_RS(sub_82421E08, 24);
WD_RENUT_HOOK_RS(sub_82433CE0, 25);
WD_RENUT_HOOK_RS(sub_82421DE8, 26);
WD_RENUT_HOOK_RS(sub_8242ABA8, 27);
WD_RENUT_HOOK_RS(sub_8242AB60, 28);
WD_RENUT_HOOK_RS(sub_82433A98, 29);
WD_RENUT_HOOK_RS(sub_82433A58, 30);
WD_RENUT_HOOK_RS(sub_8242AB88, 31);
WD_RENUT_HOOK_RS(sub_82422068, 32);
WD_RENUT_HOOK_RS(sub_82425918, 33);
WD_RENUT_HOOK_RS(sub_82433A80, 34);
WD_RENUT_HOOK_RS(sub_82422088, 35);
WD_RENUT_HOOK_RS(sub_82421E30, 36);
WD_RENUT_HOOK_RS(sub_82421E70, 37);
WD_RENUT_HOOK_RS(sub_8242ABE0, 38);
WD_RENUT_HOOK_RS(sub_82433CA0, 39);
WD_RENUT_HOOK_RS(sub_8242A608, 40);
WD_RENUT_HOOK_RS(sub_82421E58, 41);
WD_RENUT_HOOK_RS(sub_82433C88, 42);
WD_RENUT_HOOK_RS(sub_824E3F50, 43);
WD_RENUT_HOOK_RS(sub_824E4060, 44);
WD_RENUT_HOOK_RS(sub_824E40B8, 45);
WD_RENUT_HOOK_RS(sub_824E4050, 46);
WD_RENUT_HOOK_RS(sub_824E4108, 47);
WD_RENUT_HOOK_RS(sub_824E3FE0, 48);
WD_RENUT_HOOK_RS(sub_824E4010, 49);
WD_RENUT_HOOK_RS(sub_824E5508, 50);
WD_RENUT_HOOK_RS(sub_8242C290, 51);
WD_RENUT_HOOK_RS(sub_8242C358, 52);
WD_RENUT_HOOK_RS(sub_82433C50, 53);
WD_RENUT_HOOK_RS(sub_82421E98, 54);
WD_RENUT_HOOK_RS(sub_82433C18, 55);
WD_RENUT_HOOK_RS(sub_82421ED0, 56);
WD_RENUT_HOOK_RS(sub_824E4598, 57);
WD_RENUT_HOOK_RS(sub_824E4528, 58);
WD_RENUT_HOOK_RS(sub_824E4560, 59);
WD_RENUT_HOOK_RS(sub_824E4158, 60);
WD_RENUT_HOOK_RS(sub_824E4178, 61);
WD_RENUT_HOOK_RS(sub_824E41A0, 62);
WD_RENUT_HOOK_RS(sub_824E41C8, 63);
WD_RENUT_HOOK_RS(sub_824E41F0, 64);
WD_RENUT_HOOK_RS(sub_824E4218, 65);
WD_RENUT_HOOK_RS(sub_824E4240, 66);
WD_RENUT_HOOK_RS(sub_824E4268, 67);
WD_RENUT_HOOK_RS(sub_824E4288, 68);
WD_RENUT_HOOK_RS(sub_824E42A8, 69);
WD_RENUT_HOOK_RS(sub_824E42D0, 70);
WD_RENUT_HOOK_RS(sub_824E42F8, 71);
WD_RENUT_HOOK_RS(sub_824E4320, 72);
WD_RENUT_HOOK_RS(sub_824E4348, 73);
WD_RENUT_HOOK_RS(sub_824E4370, 74);
WD_RENUT_HOOK_RS(sub_824E4398, 75);
WD_RENUT_HOOK_RS(sub_824E44B8, 76);
WD_RENUT_HOOK_RS(sub_82421F08, 77);
WD_RENUT_HOOK_RS(sub_82433B68, 78);
WD_RENUT_HOOK_RS(sub_82421F98, 79);
WD_RENUT_HOOK_RS(sub_82433AD8, 80);
WD_RENUT_HOOK_RS(sub_824E45D0, 81);
WD_RENUT_HOOK_RS(sub_824E4608, 82);
WD_RENUT_HOOK_RS(sub_824E4638, 83);
WD_RENUT_HOOK_RS(sub_82433CC0, 84);
WD_RENUT_HOOK_RS(sub_824E4670, 85);
WD_RENUT_HOOK_RS(sub_824E4698, 86);
WD_RENUT_HOOK_RS(sub_824E46C8, 87);
WD_RENUT_HOOK_RS(sub_824E46F8, 88);
WD_RENUT_HOOK_RS(sub_824E4720, 89);
WD_RENUT_HOOK_RS(sub_82422028, 90);
WD_RENUT_HOOK_RS(sub_82422048, 91);
WD_RENUT_HOOK_RS(sub_8242C338, 92);
WD_RENUT_HOOK_RS(sub_82433AC0, 93);
WD_RENUT_HOOK_RS(sub_824E4820, 94);
WD_RENUT_HOOK_RS(sub_824E4830, 95);
WD_RENUT_HOOK_RS(sub_824E4750, 96);
WD_RENUT_HOOK_RS(sub_824E4780, 97);
WD_RENUT_HOOK_RS(sub_824E3D88, 98);
WD_RENUT_HOOK_RS(sub_824E3DC0, 99);
WD_RENUT_HOOK_RS(sub_824E3E30, 100);

// Watch Dogs TU4 sampler state setters (0x84082BC8, indices 0-19).
WD_RENUT_HOOK_SS(sub_824E4FC8, 0);
WD_RENUT_HOOK_SS(sub_824E5018, 1);
WD_RENUT_HOOK_SS(sub_824E5068, 2);
WD_RENUT_HOOK_SS(sub_824E4F58, 3);
WD_RENUT_HOOK_SS(sub_824E49F8, 4);
WD_RENUT_HOOK_SS(sub_824E4850, 5);
WD_RENUT_HOOK_SS(sub_824E4B98, 6);
WD_RENUT_HOOK_SS(sub_824E4DB8, 7);
WD_RENUT_HOOK_SS(sub_824E4E58, 8);
WD_RENUT_HOOK_SS(sub_824E4C98, 9);
WD_RENUT_HOOK_SS(sub_824E4AF8, 10);
WD_RENUT_HOOK_SS(sub_824E4950, 11);
WD_RENUT_HOOK_SS(sub_824E4BF0, 12);
WD_RENUT_HOOK_SS(sub_824E4ED8, 13);
WD_RENUT_HOOK_SS(sub_824E50B8, 14);
WD_RENUT_HOOK_SS(sub_824E4D10, 15);
WD_RENUT_HOOK_SS(sub_824E5110, 16);
WD_RENUT_HOOK_SS(sub_824E5168, 17);
WD_RENUT_HOOK_SS(sub_824E51C0, 18);
WD_RENUT_HOOK_SS(sub_824E5218, 19);

#undef WD_RENUT_HOOK_RS
#undef WD_RENUT_HOOK_SS

// Occlusion query hooks (Watch Dogs TU4: Issue sub_824F7C30, GetData sub_824F7EE0).
#define WD_D3DQUERY_GETDATA_HOOK(subroutine)                                                                      \
  REX_IMPORT(__imp__##subroutine, renut_query_get_data_original_##subroutine, u32(u32, u32, u32, u32));           \
  static u32 renut_query_get_data_##subroutine(u32 query, u32 data, u32 size, u32 flags) {                        \
    if (::renut::gpu::native::PollWatchdogsOcclusionQuery(query))                                                 \
      return 1u;                                                                                                  \
    return renut_query_get_data_original_##subroutine(query, data, size, flags);                                  \
  }                                                                                                               \
  WD_RENUT_HOOK(subroutine, renut_query_get_data_##subroutine)

#define WD_D3DQUERY_ISSUE_HOOK(subroutine)                                                                        \
  REX_IMPORT(__imp__##subroutine, renut_query_issue_original_##subroutine, void(u32, u32));                       \
  static void renut_query_issue_##subroutine(u32 query, u32 flags) {                                              \
    renut_query_issue_original_##subroutine(query, flags);                                                        \
    ::renut::gpu::native::NoteOcclusionIssue(query, flags);                                                       \
  }                                                                                                               \
  WD_RENUT_HOOK(subroutine, renut_query_issue_##subroutine)

WD_D3DQUERY_GETDATA_HOOK(sub_824F7EE0);
WD_D3DQUERY_ISSUE_HOOK(sub_824F7C30);
