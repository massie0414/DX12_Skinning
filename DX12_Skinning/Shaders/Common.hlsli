// =============================================================================
// シェーダー共通定義（定数バッファのレイアウトは Renderer.cpp の構造体と一致させる）
// =============================================================================
#ifndef COMMON_HLSLI
#define COMMON_HLSLI

#define MAX_BONES 64

// 表示モード（Renderer.h の DisplayMode と一致させる）
#define DISPLAY_SHADED          0
#define DISPLAY_BONE_WEIGHTS    1
#define DISPLAY_SELECTED_WEIGHT 2
#define DISPLAY_NORMALS         3

cbuffer FrameConstants : register(b0)
{
    float4x4 gViewProjection;
    float3   gCameraPosition;
    float    gTime;
    float3   gLightDirection;   // 光が進む向き（正規化済み）
    uint     gDisplayMode;
    float3   gLightColor;
    int      gSelectedBone;
    float3   gSkyColor;         // 半球ライティング: 上から来る環境光
    float    gPadding0;
    float3   gGroundColor;      // 半球ライティング: 下から来る環境光
    float    gPadding1;
    float3   gFogColor;
    float    gFogDensity;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 gWorld;
    float4   gObjectColor;
};

// ボーン行列パレット。各要素は「逆バインド行列 × ボーンの現在のモデル空間行列」。
cbuffer BoneConstants : register(b2)
{
    float4x4 gBones[MAX_BONES];
};

// HSV → RGB
float3 HsvToRgb(float h, float s, float v)
{
    float3 k = fmod(float3(5.0, 3.0, 1.0) + h * 6.0, 6.0);
    return v - v * s * saturate(min(k, 4.0 - k));
}

// ボーン番号ごとに見分けやすい色（黄金比で色相をずらす。App.cpp の BoneDebugColor と同じ）
float3 BoneColor(uint bone)
{
    return HsvToRgb(frac(bone * 0.61803398875 + 0.12), 0.7, 1.0);
}

// 0..1 の値を 青 → シアン → 緑 → 黄 → 赤 のヒートマップ色にする
float3 HeatColor(float t)
{
    t = saturate(t);
    return saturate(float3(1.5 - abs(4.0 * t - 3.0),
                           1.5 - abs(4.0 * t - 2.0),
                           1.5 - abs(4.0 * t - 1.0)));
}

// 半球環境光 + 平行光源（ランバート拡散 + Blinn-Phong 鏡面反射）
float3 Shade(float3 albedo, float3 N, float3 worldPos, float specularStrength)
{
    float3 L     = -gLightDirection;
    float3 V     = normalize(gCameraPosition - worldPos);
    float3 H     = normalize(L + V);
    float  NdotL = saturate(dot(N, L));

    float3 ambient  = lerp(gGroundColor, gSkyColor, N.y * 0.5 + 0.5);
    float3 diffuse  = gLightColor * NdotL;
    float  specular = pow(saturate(dot(N, H)), 48.0) * specularStrength * NdotL;
    return albedo * (ambient + diffuse) + gLightColor * specular;
}

// 距離フォグ（遠くの地面を背景色に溶け込ませる）
float3 ApplyFog(float3 color, float3 worldPos)
{
    float d = distance(worldPos, gCameraPosition) * gFogDensity;
    return lerp(color, gFogColor, saturate(1.0 - exp(-d * d)));
}

#endif // COMMON_HLSLI
