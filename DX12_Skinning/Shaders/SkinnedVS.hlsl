// =============================================================================
// スキニング頂点シェーダー（線形ブレンドスキニング / Linear Blend Skinning）
//
//   skinned = Σ weight[i] * (position * gBones[index[i]])
//
//  gBones[] には CPU で計算した「逆バインド行列 × ボーンの現在のモデル空間行列」が入っている。
//  バインドポーズの頂点を各ボーンに追従させた位置を、ウェイトで混ぜ合わせる。
// =============================================================================
#include "Common.hlsli"

struct VSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float3 color       : COLOR;
    uint4  boneIndices : BLENDINDICES; // 影響するボーンの番号（最大 4 本）
    float4 boneWeights : BLENDWEIGHT;  // それぞれのウェイト（合計 1）
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPos : WORLDPOS;
    float3 normal   : NORMAL;
    float3 color    : COLOR;
};

VSOutput main(VSInput input)
{
    // ウェイトで重み付けしたボーン行列を足し合わせて、この頂点用のスキニング行列を作る
    float4x4 skinMatrix =
        gBones[input.boneIndices.x] * input.boneWeights.x +
        gBones[input.boneIndices.y] * input.boneWeights.y +
        gBones[input.boneIndices.z] * input.boneWeights.z +
        gBones[input.boneIndices.w] * input.boneWeights.w;

    // 位置と法線をスキニング（このサンプルのボーンは回転と平行移動だけなので、法線も同じ行列の 3x3 で良い）
    float4 skinnedPosition = mul(float4(input.position, 1.0), skinMatrix);
    float3 skinnedNormal   = mul(input.normal, (float3x3)skinMatrix);

    // モデル空間 → ワールド空間 → クリップ空間
    float4 worldPosition = mul(skinnedPosition, gWorld);

    VSOutput output;
    output.position = mul(worldPosition, gViewProjection);
    output.worldPos = worldPosition.xyz / worldPosition.w;
    output.normal   = mul(skinnedNormal, (float3x3)gWorld);

    // 表示モードに応じて頂点色を決める
    float3 color = input.color;
    if (gDisplayMode == DISPLAY_BONE_WEIGHTS)
    {
        // 各ボーンの色をウェイトで混ぜる。関節付近では 2 本のボーンの色がグラデーションになる。
        color = BoneColor(input.boneIndices.x) * input.boneWeights.x +
                BoneColor(input.boneIndices.y) * input.boneWeights.y +
                BoneColor(input.boneIndices.z) * input.boneWeights.z +
                BoneColor(input.boneIndices.w) * input.boneWeights.w;
    }
    else if (gDisplayMode == DISPLAY_SELECTED_WEIGHT)
    {
        // 選択中のボーンがこの頂点に与えているウェイトをヒートマップで表示する
        float weight = 0.0;
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            weight += (input.boneIndices[i] == (uint)gSelectedBone) ? input.boneWeights[i] : 0.0;
        }
        color = HeatColor(weight);
    }
    output.color = color;
    return output;
}
