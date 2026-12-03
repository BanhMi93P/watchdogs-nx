// watchdogs-nx (watchdogs_renut_fmt8_alias): resolve a colour target (e.g. k_8_8_8_8) into an
// 8-bit Fmt8 (R8_UNORM) destination, selecting the channel written on the console (alpha .w for
// D3DFMT_A8, red .x for D3DFMT_L8) and applying any resolve exponent bias scale.
#include "utility.hlsli"

float4 main(float4 position : SV_Position) : SV_Target0
{
    const int2 texel = int2(position.xy) + int2(g_Push.translate);
    const float4 c = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(int3(texel, 0)) * g_Push.scale.x;
    const uint ch = uint(g_Push.param0 + 0.5);
    const float v = (ch == 3u) ? c.w : (ch == 2u) ? c.z : (ch == 1u) ? c.y : c.x;
    return float4(v, v, v, v);
}
