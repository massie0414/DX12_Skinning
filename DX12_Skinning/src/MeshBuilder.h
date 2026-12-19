#pragma once

// =============================================================================
// スキンメッシュの頂点形式と、回転体（旋盤 / lathe）でメッシュを組み立てるビルダー
// =============================================================================

#include "Common.h"

#include <vector>

// スキニング用の頂点。入力レイアウト（Renderer.cpp）と HLSL の VSInput に対応する。
struct SkinnedVertex
{
    DirectX::XMFLOAT3 position;       // バインドポーズでのモデル空間位置
    DirectX::XMFLOAT3 normal;         // バインドポーズでのモデル空間法線
    DirectX::XMFLOAT3 color;          // 頂点色（線形空間）
    uint8_t           boneIndices[4]; // 影響するボーンの番号（最大 4 本）  -> BLENDINDICES
    DirectX::XMFLOAT4 boneWeights;    // 各ボーンのウェイト（合計 1）       -> BLENDWEIGHT
};

// 1 頂点に影響するボーンとウェイト
struct BoneInfluence
{
    uint8_t bones[4]   = { 0, 0, 0, 0 };
    float   weights[4] = { 1.0f, 0.0f, 0.0f, 0.0f };

    // 1 本のボーンだけに 100% 追従する
    static BoneInfluence Single(int bone);
    // boneA と boneB を (1 - weightB) : weightB で混ぜる
    static BoneInfluence Blend(int boneA, int boneB, float weightB);
};

// 回転体の 1 リング（軸方向の位置 t に置かれた楕円の断面）
struct LatheRing
{
    float             t = 0.0f;       // 軸方向の位置
    float             radiusU = 0.0f; // U 方向の半径
    float             radiusV = 0.0f; // V 方向の半径
    BoneInfluence     influence;      // このリングの頂点に設定するボーンウェイト
    DirectX::XMFLOAT3 color = {};
};

class MeshBuilder
{
public:
    // origin から axis 方向へ伸びる回転体を追加する。
    // referenceU は断面の U 軸の向き（axis に直交化して使う）。V = axis × U。
    // segments は断面 1 周の分割数。法線は面法線を平均して求める。
    void AddLathe(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& axis,
                  const DirectX::XMFLOAT3& referenceU, const std::vector<LatheRing>& rings, int segments);

    std::vector<SkinnedVertex> vertices;
    std::vector<uint32_t>      indices;
};
