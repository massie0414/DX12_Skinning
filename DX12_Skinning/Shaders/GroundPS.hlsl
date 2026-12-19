// =============================================================================
// 地面のピクセルシェーダー（50cm 角のチェッカー + 1m ごとのグリッド線）
// =============================================================================
#include "Common.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
};

float4 main(PSInput input) : SV_Target
{
    float2 p = input.worldPos.xz;

    // チェッカー模様
    float2 cell    = floor(p / 0.5);
    float  checker = fmod(abs(cell.x + cell.y), 2.0);
    float3 albedo  = lerp(float3(0.085, 0.090, 0.100), float3(0.115, 0.120, 0.130), checker);

    // 1m ごとのグリッド線（画面上の太さが一定になるよう fwidth で調整）
    float2 grid     = abs(frac(p - 0.5) - 0.5) / fwidth(p);
    float  gridLine = 1.0 - saturate(min(grid.x, grid.y));
    albedo = lerp(albedo, float3(0.045, 0.048, 0.055), gridLine * 0.8);

    float3 color = Shade(albedo, float3(0.0, 1.0, 0.0), input.worldPos, 0.0);
    return float4(ApplyFog(color, input.worldPos), 1.0);
}
