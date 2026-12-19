// =============================================================================
// スキンメッシュのピクセルシェーダー
// =============================================================================
#include "Common.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
    float3 normal   : NORMAL;
    float3 color    : COLOR;
};

float4 main(PSInput input) : SV_Target
{
    float3 N = normalize(input.normal);
    float3 color;

    if (gDisplayMode == DISPLAY_NORMALS)
    {
        // スキニング後の法線をそのまま色にする（sRGB 出力なので線形に戻しておく）
        color = pow(N * 0.5 + 0.5, 2.2);
    }
    else if (gDisplayMode == DISPLAY_SELECTED_WEIGHT)
    {
        // ヒートマップの色が読み取りやすいように、陰影は控えめにする
        float lambert = saturate(dot(N, -gLightDirection)) * 0.5 + 0.5;
        color = input.color * (0.35 + 0.65 * lambert);
    }
    else
    {
        float specular = (gDisplayMode == DISPLAY_SHADED) ? 0.25 : 0.05;
        color = Shade(input.color, N, input.worldPos, specular);
    }
    return float4(color, 1.0);
}
