// =============================================================================
// スケルトン表示用の線の頂点シェーダー（頂点はワールド空間で渡される）
// =============================================================================
#include "Common.hlsli"

struct VSInput
{
    float3 position : POSITION;
    float4 color    : COLOR;
};

struct VSOutput
{
    float4 position : SV_Position;
    float4 color    : COLOR;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = mul(float4(input.position, 1.0), gViewProjection);
    output.color    = input.color;
    return output;
}
