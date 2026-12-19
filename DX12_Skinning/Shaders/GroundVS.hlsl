// =============================================================================
// 地面の頂点シェーダー
// =============================================================================
#include "Common.hlsli"

struct VSInput
{
    float3 position : POSITION;
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
};

VSOutput main(VSInput input)
{
    float4 worldPosition = mul(float4(input.position, 1.0), gWorld);

    VSOutput output;
    output.position = mul(worldPosition, gViewProjection);
    output.worldPos = worldPosition.xyz;
    return output;
}
