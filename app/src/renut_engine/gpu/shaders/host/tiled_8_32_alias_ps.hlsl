// watchdogs-nx (watchdogs_renut_fmt8_alias): bidirectional Xenos 2D tiled 8bpp (W x H, R8_UNORM)
// <-> 32bpp (W/4 x H, R8G8B8A8_UNORM) reinterpretation alias.
// Closed-form bit permutation matching TiledOffset2D (texture_layout.cpp) with 0 error for all
// pitch_32 % 32 == 0 and pitch_8 == 4 * pitch_32.
//   g_Push.scale     = float2(src_alloc_w / src_guest_w, src_alloc_h / src_guest_h) (1,1 at 1x)
//   g_Push.translate = float2(dst_guest_w / dst_alloc_w, dst_guest_h / dst_alloc_h) (1,1 at 1x)
//   g_Push.param0    = mode bitmask: bit 0 (0: 8->32, 1: 32->8), bit 1 (swap_rb), bit 2 (swap_8in32)
#include "utility.hlsli"

float4 main(float4 position : SV_Position) : SV_Target0
{
    const uint mode = uint(g_Push.param0 + 0.5);
    const uint2 p = uint2(floor(position.xy * g_Push.translate));
    const uint idx = NonUniformResourceIndex(g_Push.textureIndex);
    uint src_w = 1u, src_h = 1u;
    g_Textures[idx].GetDimensions(src_w, src_h);
    const int2 max_src = int2(int(src_w) - 1, int(src_h) - 1);
    const bool swap_rb = (mode & 2u) != 0u;
    const bool swap_8in32 = (mode & 4u) != 0u;

    if ((mode & 1u) == 0u)
    {
        // 8bpp (W x H) -> 32bpp (W/4 x H): gather 4 consecutive 8-bit pixels at (x8..x8+3, y8)
        const uint x32 = p.x;
        const uint y32 = p.y;
        const uint gx8 = (x32 & ~31u) | (x32 & 1u) | ((x32 >> 2) & 2u)
                       | ((((x32 >> 4) ^ (y32 >> 1) ^ (y32 >> 3)) & 1u) << 2)
                       | ((y32 << 1) & 24u);
        const uint y8  = (y32 & ~15u) | (y32 & 1u) | (x32 & 6u) | ((y32 << 2) & 8u);
        const float sx = g_Push.scale.x;
        const float sy = g_Push.scale.y;
        const int by = clamp(int(floor((float(y8) + 0.5) * sy)), 0, max_src.y);
        const uint bx = gx8 << 2;
        const float b0 = g_Textures[idx].Load(int3(clamp(int(floor((float(bx + 0u) + 0.5) * sx)), 0, max_src.x), by, 0)).x;
        const float b1 = g_Textures[idx].Load(int3(clamp(int(floor((float(bx + 1u) + 0.5) * sx)), 0, max_src.x), by, 0)).x;
        const float b2 = g_Textures[idx].Load(int3(clamp(int(floor((float(bx + 2u) + 0.5) * sx)), 0, max_src.x), by, 0)).x;
        const float b3 = g_Textures[idx].Load(int3(clamp(int(floor((float(bx + 3u) + 0.5) * sx)), 0, max_src.x), by, 0)).x;
        const float4 gpu_xyzw = swap_8in32 ? float4(b3, b2, b1, b0) : float4(b0, b1, b2, b3);
        return swap_rb ? gpu_xyzw.zyxw : gpu_xyzw;
    }
    else
    {
        // 32bpp (W/4 x H) -> 8bpp (W x H): pick byte lane (x8 & 3) from (x32, y32)
        const uint x8 = p.x;
        const uint y8 = p.y;
        const uint gx8 = x8 >> 2;
        const uint lane = x8 & 3u;
        const uint x32 = (gx8 & ~31u) | (gx8 & 1u) | (y8 & 6u) | ((gx8 << 2) & 8u)
                       | ((((gx8 >> 2) ^ (y8 >> 3) ^ (gx8 >> 4)) & 1u) << 4);
        const uint y32 = (y8 & ~15u) | (y8 & 1u) | ((y8 >> 2) & 2u) | ((gx8 >> 1) & 12u);
        const int tx = clamp(int(floor((float(x32) + 0.5) * g_Push.scale.x)), 0, max_src.x);
        const int ty = clamp(int(floor((float(y32) + 0.5) * g_Push.scale.y)), 0, max_src.y);
        const float4 host_rgba = g_Textures[idx].Load(int3(tx, ty, 0));
        const float4 gpu_xyzw = swap_rb ? host_rgba.zyxw : host_rgba;
        const float4 bytes = swap_8in32 ? gpu_xyzw.wzyx : gpu_xyzw;
        const float v = (lane == 0u) ? bytes.x : (lane == 1u) ? bytes.y : (lane == 2u) ? bytes.z : bytes.w;
        return float4(v, v, v, v);
    }
}
