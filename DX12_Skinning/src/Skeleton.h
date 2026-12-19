#pragma once

// =============================================================================
// スケルトン（ボーン階層）とキーフレームアニメーション
//
//  スキニングの CPU 側の処理はすべてここにある:
//    1. アニメーションクリップから時刻 t のローカルポーズを補間して取り出す
//    2. ローカルポーズを親 → 子の順に掛け合わせ、各ボーンのモデル空間行列を求める
//    3. モデル空間行列に逆バインド行列を掛けて「スキニング行列」を作る
//  スキニング行列は定数バッファで GPU に渡し、頂点シェーダーで頂点を変形する。
//
//  行列は DirectXMath の規約（行ベクトル: v' = v * M）で扱う。
// =============================================================================

#include "Common.h"

#include <string>
#include <vector>

// ボーン 1 本分のローカル変形（親ボーン空間）。
// このサンプルではスケールは扱わず、平行移動と回転（クォータニオン）だけを持つ。
struct BoneTransform
{
    DirectX::XMFLOAT3 translation = { 0.0f, 0.0f, 0.0f };
    DirectX::XMFLOAT4 rotation    = { 0.0f, 0.0f, 0.0f, 1.0f };
};

// 全ボーンのローカル変形をまとめたもの = ポーズ
using Pose = std::vector<BoneTransform>;

struct Bone
{
    std::string         name;
    int                 parent = -1;          // 親ボーンの番号（ルートは -1）
    DirectX::XMFLOAT3   bindTranslation = {}; // バインドポーズでの親空間における位置
    DirectX::XMFLOAT3   tail = {};            // 表示用: ボーンの先端（ボーン自身のローカル空間）
    DirectX::XMFLOAT4X4 inverseBind = {};     // バインドポーズにおけるモデル空間行列の逆行列
};

class Skeleton
{
public:
    // ボーンを追加して番号を返す。親は必ず子より先に追加すること
    // （配列の並び順がそのまま階層の評価順になる）。
    int AddBone(const std::string& name, int parent,
                const DirectX::XMFLOAT3& bindTranslation, const DirectX::XMFLOAT3& tail);

    // 全ボーンを追加し終えたら呼ぶ。逆バインド行列を計算する。
    void Finalize();

    size_t      BoneCount() const { return m_bones.size(); }
    const Bone& GetBone(size_t index) const { return m_bones[index]; }
    int         FindBone(const std::string& name) const;

    // バインドポーズ（このサンプルでは T ポーズ）をローカル変形として返す。
    Pose BindPose() const;

    // ローカルポーズ → 各ボーンのモデル空間行列
    void ComputeModelMatrices(const Pose& pose, std::vector<DirectX::XMFLOAT4X4>& outModel) const;

    // モデル空間行列 → スキニング行列（逆バインド行列 × モデル空間行列）
    void ComputeSkinMatrices(const std::vector<DirectX::XMFLOAT4X4>& model,
                             std::vector<DirectX::XMFLOAT4X4>& outSkin) const;

private:
    std::vector<Bone> m_bones;
};

// キーフレームアニメーション。
// DCC ツールから書き出した「ベイク済み」データと同じく、
// 各キーフレームが全ボーンのローカル変形を持つ。
class AnimationClip
{
public:
    AnimationClip(std::string name, float duration, bool loop);

    // キーフレームを追加する（時刻は昇順で追加すること）。
    void AddKeyframe(float time, const Pose& pose);

    // 時刻 time のポーズを、前後のキーフレームから補間して求める。
    void Sample(float time, Pose& outPose) const;

    const std::string& Name() const { return m_name; }
    float              Duration() const { return m_duration; }
    bool               IsLooping() const { return m_loop; }
    size_t             KeyframeCount() const { return m_times.size(); }

private:
    std::string        m_name;
    float              m_duration = 0.0f;
    bool               m_loop = true;
    std::vector<float> m_times; // キーフレームの時刻
    std::vector<Pose>  m_keys;  // キーフレームごとのポーズ
};

// 2 つのポーズを補間する（平行移動は線形補間、回転は球面線形補間）。
// t = 0 で a、t = 1 で b。
void BlendPoses(const Pose& a, const Pose& b, float t, Pose& outPose);
