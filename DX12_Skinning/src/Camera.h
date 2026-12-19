#pragma once

// =============================================================================
// 注視点のまわりを回るオービットカメラ
// =============================================================================

#include "Common.h"

#include <algorithm>
#include <cmath>

class OrbitCamera
{
public:
    OrbitCamera() { Reset(); }

    void Reset()
    {
        m_target   = { 0.0f, 0.95f, 0.0f };
        m_yaw      = DirectX::XMConvertToRadians(30.0f);
        m_pitch    = DirectX::XMConvertToRadians(10.0f);
        m_distance = 3.6f;
    }

    void SetYawPitchDistance(float yawDeg, float pitchDeg, float distance)
    {
        m_yaw      = DirectX::XMConvertToRadians(yawDeg);
        m_pitch    = std::clamp(DirectX::XMConvertToRadians(pitchDeg), -kPitchLimit, kPitchLimit);
        m_distance = std::clamp(distance, kMinDistance, kMaxDistance);
    }

    float YawDegrees() const { return DirectX::XMConvertToDegrees(m_yaw); }
    float PitchDegrees() const { return DirectX::XMConvertToDegrees(m_pitch); }
    float Distance() const { return m_distance; }

    void Rotate(float deltaYaw, float deltaPitch)
    {
        m_yaw += deltaYaw;
        m_pitch = std::clamp(m_pitch + deltaPitch, -kPitchLimit, kPitchLimit);
    }

    void Zoom(float factor)
    {
        m_distance = std::clamp(m_distance * factor, kMinDistance, kMaxDistance);
    }

    // 画面上のドラッグ量（ピクセル）だけ注視点を平行移動する。
    void Pan(float dxPixels, float dyPixels, float fovY, float viewportHeight)
    {
        using namespace DirectX;
        const XMFLOAT3 eye      = Position();
        const XMVECTOR position = XMLoadFloat3(&eye);
        const XMVECTOR target   = XMLoadFloat3(&m_target);
        const XMVECTOR forward  = XMVector3Normalize(XMVectorSubtract(target, position));
        const XMVECTOR right    = XMVector3Normalize(XMVector3Cross(XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), forward));
        const XMVECTOR up       = XMVector3Cross(forward, right);

        // 注視点の距離で 1 ピクセルが何メートルに相当するか
        const float metersPerPixel = 2.0f * m_distance * std::tan(fovY * 0.5f) / std::max(1.0f, viewportHeight);
        const XMVECTOR offset = XMVectorAdd(XMVectorScale(right, -dxPixels * metersPerPixel),
                                            XMVectorScale(up, dyPixels * metersPerPixel));
        XMStoreFloat3(&m_target, XMVectorAdd(target, offset));
    }

    DirectX::XMFLOAT3 Position() const
    {
        const float cosPitch = std::cos(m_pitch);
        return { m_target.x + m_distance * cosPitch * std::sin(m_yaw),
                 m_target.y + m_distance * std::sin(m_pitch),
                 m_target.z + m_distance * cosPitch * std::cos(m_yaw) };
    }

    DirectX::XMMATRIX ViewMatrix() const
    {
        using namespace DirectX;
        const XMFLOAT3 position = Position();
        return XMMatrixLookAtLH(XMLoadFloat3(&position), XMLoadFloat3(&m_target), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    }

private:
    static constexpr float kPitchLimit  = 1.45f;
    static constexpr float kMinDistance = 0.5f;
    static constexpr float kMaxDistance = 25.0f;

    DirectX::XMFLOAT3 m_target = {};
    float             m_yaw = 0.0f;
    float             m_pitch = 0.0f;
    float             m_distance = 1.0f;
};
