#pragma once

// =============================================================================
// 手続き的に生成する人型キャラクター（スケルトン + スキンメッシュ + アニメーション）
//
//  外部のモデルファイルを使わずに、コードだけでスキニングの全工程を確認できるようにしている。
//   - スケルトン : 19 本のボーン（T ポーズがバインドポーズ）
//   - メッシュ   : 楕円断面の回転体を組み合わせた体。関節付近は 2 本のボーンのウェイトを混ぜる
//   - アニメーション : 手続き的に作った動きを 30fps でキーフレームにベイクしたクリップ
// =============================================================================

#include "MeshBuilder.h"
#include "Skeleton.h"

#include <vector>

struct CharacterModel
{
    Skeleton                   skeleton;
    std::vector<SkinnedVertex> vertices;
    std::vector<uint32_t>      indices;
    std::vector<AnimationClip> clips; // [0] バインドポーズ, [1] 歩く, [2] 手を振る, [3] ジャンピングジャック
};

CharacterModel CreateHumanoidCharacter();
