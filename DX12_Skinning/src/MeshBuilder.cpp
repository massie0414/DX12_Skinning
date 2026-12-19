#include "MeshBuilder.h"

#include <algorithm>
#include <cmath>

using namespace DirectX;

BoneInfluence BoneInfluence::Single(int bone)
{
    BoneInfluence influence;
    influence.bones[0]   = static_cast<uint8_t>(bone);
    influence.weights[0] = 1.0f;
    return influence;
}

BoneInfluence BoneInfluence::Blend(int boneA, int boneB, float weightB)
{
    weightB = std::clamp(weightB, 0.0f, 1.0f);
    BoneInfluence influence;
    influence.bones[0]   = static_cast<uint8_t>(boneA);
    influence.bones[1]   = static_cast<uint8_t>(boneB);
    influence.weights[0] = 1.0f - weightB;
    influence.weights[1] = weightB;
    return influence;
}

void MeshBuilder::AddLathe(const XMFLOAT3& origin, const XMFLOAT3& axis, const XMFLOAT3& referenceU,
                           const std::vector<LatheRing>& rings, int segments)
{
    if (rings.size() < 2 || segments < 3)
    {
        return;
    }

    // 断面の座標系 (U, V, D) を作る。V = D × U とすると U × V = D になる。
    const XMVECTOR o = XMLoadFloat3(&origin);
    const XMVECTOR d = XMVector3Normalize(XMLoadFloat3(&axis));
    XMVECTOR       u = XMLoadFloat3(&referenceU);
    u                = XMVector3Normalize(XMVectorSubtract(u, XMVectorMultiply(XMVector3Dot(u, d), d)));
    const XMVECTOR v = XMVector3Cross(d, u);

    const uint32_t baseVertex = static_cast<uint32_t>(vertices.size());
    const uint32_t firstIndex = static_cast<uint32_t>(indices.size());
    const uint32_t segs       = static_cast<uint32_t>(segments);

    // ---- 頂点 ----
    for (const LatheRing& ring : rings)
    {
        const XMVECTOR center = XMVectorAdd(o, XMVectorScale(d, ring.t));
        for (uint32_t k = 0; k < segs; ++k)
        {
            const float    theta    = XM_2PI * static_cast<float>(k) / static_cast<float>(segs);
            const XMVECTOR position = XMVectorAdd(center,
                XMVectorAdd(XMVectorScale(u, ring.radiusU * std::cos(theta)),
                            XMVectorScale(v, ring.radiusV * std::sin(theta))));

            SkinnedVertex vertex = {};
            XMStoreFloat3(&vertex.position, position);
            vertex.normal = { 0.0f, 0.0f, 0.0f };
            vertex.color  = ring.color;
            for (int j = 0; j < 4; ++j)
            {
                vertex.boneIndices[j] = ring.influence.bones[j];
            }
            vertex.boneWeights = { ring.influence.weights[0], ring.influence.weights[1],
                                   ring.influence.weights[2], ring.influence.weights[3] };
            vertices.push_back(vertex);
        }
    }

    // ---- インデックス ----
    // Direct3D の既定では「時計回りが表」。(U, V, D) が U × V = D の関係のとき、
    // 下の順序で外側から見て時計回りになる（面法線 (b - a) × (c - a) が外を向く）。
    const uint32_t ringCount = static_cast<uint32_t>(rings.size());
    for (uint32_t i = 0; i + 1 < ringCount; ++i)
    {
        for (uint32_t k = 0; k < segs; ++k)
        {
            const uint32_t k1 = (k + 1) % segs;
            const uint32_t a  = baseVertex + i * segs + k;
            const uint32_t b  = baseVertex + i * segs + k1;
            const uint32_t c  = baseVertex + (i + 1) * segs + k;
            const uint32_t e  = baseVertex + (i + 1) * segs + k1;
            indices.insert(indices.end(), { a, b, c, b, e, c });
        }
    }

    // ---- 法線: 面法線（面積で重み付け）を頂点ごとに足し合わせて正規化 ----
    for (size_t n = firstIndex; n + 2 < indices.size(); n += 3)
    {
        SkinnedVertex& v0 = vertices[indices[n + 0]];
        SkinnedVertex& v1 = vertices[indices[n + 1]];
        SkinnedVertex& v2 = vertices[indices[n + 2]];
        const XMVECTOR p0 = XMLoadFloat3(&v0.position);
        const XMVECTOR p1 = XMLoadFloat3(&v1.position);
        const XMVECTOR p2 = XMLoadFloat3(&v2.position);
        const XMVECTOR faceNormal = XMVector3Cross(XMVectorSubtract(p1, p0), XMVectorSubtract(p2, p0));
        for (SkinnedVertex* vertex : { &v0, &v1, &v2 })
        {
            XMStoreFloat3(&vertex->normal, XMVectorAdd(XMLoadFloat3(&vertex->normal), faceNormal));
        }
    }
    for (size_t n = baseVertex; n < vertices.size(); ++n)
    {
        const XMVECTOR normal = XMLoadFloat3(&vertices[n].normal);
        if (XMVectorGetX(XMVector3LengthSq(normal)) > 1e-20f)
        {
            XMStoreFloat3(&vertices[n].normal, XMVector3Normalize(normal));
        }
        else
        {
            XMStoreFloat3(&vertices[n].normal, d);
        }
    }
}
