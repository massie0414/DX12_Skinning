#include "Skeleton.h"

#include <algorithm>
#include <cmath>

using namespace DirectX;

// -----------------------------------------------------------------------------
// Skeleton
// -----------------------------------------------------------------------------

int Skeleton::AddBone(const std::string& name, int parent, const XMFLOAT3& bindTranslation, const XMFLOAT3& tail)
{
    if (parent >= static_cast<int>(m_bones.size()))
    {
        throw std::runtime_error("Skeleton::AddBone: 親ボーンは子ボーンより先に追加してください。");
    }

    Bone bone;
    bone.name            = name;
    bone.parent          = parent;
    bone.bindTranslation = bindTranslation;
    bone.tail            = tail;
    XMStoreFloat4x4(&bone.inverseBind, XMMatrixIdentity());
    m_bones.push_back(bone);
    return static_cast<int>(m_bones.size()) - 1;
}

void Skeleton::Finalize()
{
    // バインドポーズでのモデル空間行列を求め、その逆行列を保存しておく。
    // 逆バインド行列は「モデル空間の頂点 → ボーンのローカル空間」への変換になる。
    std::vector<XMFLOAT4X4> bindModel;
    ComputeModelMatrices(BindPose(), bindModel);
    for (size_t i = 0; i < m_bones.size(); ++i)
    {
        const XMMATRIX model = XMLoadFloat4x4(&bindModel[i]);
        XMStoreFloat4x4(&m_bones[i].inverseBind, XMMatrixInverse(nullptr, model));
    }
}

int Skeleton::FindBone(const std::string& name) const
{
    for (size_t i = 0; i < m_bones.size(); ++i)
    {
        if (m_bones[i].name == name)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

Pose Skeleton::BindPose() const
{
    Pose pose(m_bones.size());
    for (size_t i = 0; i < m_bones.size(); ++i)
    {
        pose[i].translation = m_bones[i].bindTranslation;
        pose[i].rotation    = { 0.0f, 0.0f, 0.0f, 1.0f };
    }
    return pose;
}

void Skeleton::ComputeModelMatrices(const Pose& pose, std::vector<XMFLOAT4X4>& outModel) const
{
    outModel.resize(m_bones.size());
    for (size_t i = 0; i < m_bones.size(); ++i)
    {
        const BoneTransform& local = pose[i];

        // ローカル行列 = 回転 → 平行移動（行ベクトル規約なので左から順に適用される）
        XMMATRIX matrix = XMMatrixRotationQuaternion(XMLoadFloat4(&local.rotation)) *
                          XMMatrixTranslation(local.translation.x, local.translation.y, local.translation.z);

        // 親のモデル空間行列を右から掛けると、このボーンのモデル空間行列になる。
        // 親は必ず先に計算済み（AddBone の順序の約束による）。
        const int parent = m_bones[i].parent;
        if (parent >= 0)
        {
            matrix = matrix * XMLoadFloat4x4(&outModel[static_cast<size_t>(parent)]);
        }
        XMStoreFloat4x4(&outModel[i], matrix);
    }
}

void Skeleton::ComputeSkinMatrices(const std::vector<XMFLOAT4X4>& model, std::vector<XMFLOAT4X4>& outSkin) const
{
    outSkin.resize(m_bones.size());
    for (size_t i = 0; i < m_bones.size(); ++i)
    {
        // バインドポーズの頂点を、逆バインド行列でボーンのローカル空間へ戻し、
        // 現在のボーンのモデル空間行列で再びモデル空間へ移す。
        const XMMATRIX skin = XMLoadFloat4x4(&m_bones[i].inverseBind) * XMLoadFloat4x4(&model[i]);
        XMStoreFloat4x4(&outSkin[i], skin);
    }
}

// -----------------------------------------------------------------------------
// AnimationClip
// -----------------------------------------------------------------------------

AnimationClip::AnimationClip(std::string name, float duration, bool loop)
    : m_name(std::move(name))
    , m_duration(duration)
    , m_loop(loop)
{
}

void AnimationClip::AddKeyframe(float time, const Pose& pose)
{
    if (!m_times.empty() && time <= m_times.back())
    {
        throw std::runtime_error("AnimationClip::AddKeyframe: キーフレームの時刻は昇順で追加してください。");
    }
    m_times.push_back(time);
    m_keys.push_back(pose);
}

void AnimationClip::Sample(float time, Pose& outPose) const
{
    if (m_keys.empty())
    {
        return;
    }
    if (m_keys.size() == 1 || m_duration <= 0.0f)
    {
        outPose = m_keys.front();
        return;
    }

    // ループ再生なら [0, duration) に折り返し、そうでなければ範囲内に収める。
    if (m_loop)
    {
        time = std::fmod(time, m_duration);
        if (time < 0.0f)
        {
            time += m_duration;
        }
    }
    else
    {
        time = std::clamp(time, 0.0f, m_duration);
    }

    // time を挟む 2 つのキーフレームを二分探索で見つける。
    const auto next = std::upper_bound(m_times.begin(), m_times.end(), time);
    if (next == m_times.begin())
    {
        outPose = m_keys.front();
        return;
    }
    if (next == m_times.end())
    {
        outPose = m_keys.back();
        return;
    }
    const size_t k1 = static_cast<size_t>(next - m_times.begin());
    const size_t k0 = k1 - 1;
    const float  t  = (time - m_times[k0]) / (m_times[k1] - m_times[k0]);
    BlendPoses(m_keys[k0], m_keys[k1], t, outPose);
}

// -----------------------------------------------------------------------------

void BlendPoses(const Pose& a, const Pose& b, float t, Pose& outPose)
{
    const size_t count = std::min(a.size(), b.size());
    outPose.resize(count);
    for (size_t i = 0; i < count; ++i)
    {
        const XMVECTOR translationA = XMLoadFloat3(&a[i].translation);
        const XMVECTOR translationB = XMLoadFloat3(&b[i].translation);
        const XMVECTOR rotationA    = XMLoadFloat4(&a[i].rotation);
        const XMVECTOR rotationB    = XMLoadFloat4(&b[i].rotation);

        // XMQuaternionSlerp は内積の符号を見て最短経路で補間してくれる。
        XMStoreFloat3(&outPose[i].translation, XMVectorLerp(translationA, translationB, t));
        XMStoreFloat4(&outPose[i].rotation, XMQuaternionNormalize(XMQuaternionSlerp(rotationA, rotationB, t)));
    }
}
