#include "App.h"

#include <algorithm>
#include <cmath>

using namespace DirectX;

namespace
{
    constexpr float kCrossFadeSeconds = 0.35f;        // アニメーション切り替え時のクロスフェード時間
    constexpr float kFrameStep        = 1.0f / 30.0f; // 一時停止中のコマ送り量
    constexpr float kFovY             = XMConvertToRadians(45.0f);
    constexpr float kPlaybackSpeeds[] = { 0.1f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f }; // [4] が等速

    // 光が進む向き（左前方の上から照らす）
    constexpr XMFLOAT3 kLightDirection = { 0.45f, -1.0f, -0.45f };

    const wchar_t* const kHelpText =
        L"【マウス】\n"
        L"  左ドラッグ\tカメラを回転\n"
        L"  右ドラッグ\tカメラを平行移動\n"
        L"  ホイール\tズーム\n"
        L"\n"
        L"【キーボード】\n"
        L"  1 / 2 / 3\t歩く / 手を振る / ジャンピングジャック\n"
        L"  0\t\tバインドポーズ (T ポーズ)\n"
        L"  Space\t\t一時停止 / 再開\n"
        L"  ← / →\t\t一時停止中にコマ送り\n"
        L"  ↑ / ↓\t\t再生速度を変更\n"
        L"  V\t\t表示モードを切り替え (Shift+V で逆順)\n"
        L"  Q / E\t\t選択ボーンを変更\n"
        L"  B\t\tスケルトン (ボーン) の表示\n"
        L"  W\t\tワイヤーフレーム\n"
        L"  S\t\t影の表示\n"
        L"  R\t\tカメラをリセット\n"
        L"  P\t\tスクリーンショットを保存 (PNG)\n"
        L"  F1 / H\t\tこのヘルプ\n"
        L"  Esc\t\t終了\n"
        L"\n"
        L"表示モード: シェーディング → ボーンウェイト → 選択ボーンのウェイト → 法線";

    double NowSeconds()
    {
        static const LARGE_INTEGER frequency = []
        {
            LARGE_INTEGER value;
            QueryPerformanceFrequency(&value);
            return value;
        }();
        LARGE_INTEGER counter;
        QueryPerformanceCounter(&counter);
        return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
    }

    // ボーンごとの表示色（HLSL の BoneColor() と同じ計算）
    XMFLOAT4 BoneDebugColor(int bone)
    {
        const float hue        = std::fmod(static_cast<float>(bone) * 0.61803398875f + 0.12f, 1.0f);
        const float saturation = 0.7f;
        const float value      = 1.0f;
        const auto  channel    = [&](float n)
        {
            const float k = std::fmod(n + hue * 6.0f, 6.0f);
            return value - value * saturation * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f);
        };
        return { channel(5.0f), channel(3.0f), channel(1.0f), 1.0f };
    }

    const wchar_t* DisplayModeName(DisplayMode mode)
    {
        switch (mode)
        {
        case DisplayMode::Shaded:             return L"シェーディング";
        case DisplayMode::BoneWeights:        return L"ボーンウェイト";
        case DisplayMode::SelectedBoneWeight: return L"選択ボーンのウェイト";
        case DisplayMode::Normals:            return L"法線";
        default:                              return L"?";
        }
    }

    // ボーン名または番号からボーンを探す（見つからなければ 0）
    int ResolveBone(const Skeleton& skeleton, const std::wstring& nameOrIndex)
    {
        int index = -1;
        const bool numeric = !nameOrIndex.empty() &&
            std::all_of(nameOrIndex.begin(), nameOrIndex.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
        if (numeric)
        {
            index = _wtoi(nameOrIndex.c_str());
        }
        else
        {
            index = skeleton.FindBone(WideToUtf8(nameOrIndex));
        }
        return (index >= 0 && index < static_cast<int>(skeleton.BoneCount())) ? index : 0;
    }

    // ループするクリップの再生時刻を [0, duration) に収める（長時間再生での精度低下を防ぐ）
    float WrapTime(const AnimationClip& clip, float time)
    {
        if (!clip.IsLooping() || clip.Duration() <= 0.0f)
        {
            return time;
        }
        time = std::fmod(time, clip.Duration());
        return time < 0.0f ? time + clip.Duration() : time;
    }
} // namespace

App::App(const AppOptions& options)
    : m_options(options)
{
    XMStoreFloat4x4(&m_characterWorld, XMMatrixIdentity());
}

App::~App()
{
    m_renderer.WaitForGpu();
    if (m_log)
    {
        fclose(m_log);
        m_log = nullptr;
    }
}

void App::Log(const std::string& text)
{
    OutputDebugStringW(Utf8ToWide(text + "\n").c_str());
    if (m_log)
    {
        fprintf(m_log, "%s\n", text.c_str());
        fflush(m_log);
    }
}

void App::Initialize(HWND hwnd)
{
    m_hwnd = hwnd;
    if (!m_options.logPath.empty() && _wfopen_s(&m_log, m_options.logPath.c_str(), L"wb") != 0)
    {
        m_log = nullptr;
    }

    RECT client = {};
    GetClientRect(hwnd, &client);
    m_renderer.Initialize(hwnd, static_cast<UINT>(client.right - client.left),
                          static_cast<UINT>(client.bottom - client.top), m_options.useWarp);

    // キャラクター（スケルトン・メッシュ・アニメーション）を作って GPU に送る
    m_character = CreateHumanoidCharacter();
    m_renderer.SetCharacterMesh(m_character.vertices, m_character.indices);

    // コマンドライン設定の反映
    const int clipCount = static_cast<int>(m_character.clips.size());
    m_current.clip = std::clamp(m_options.clip, 0, clipCount - 1);
    m_current.time = m_options.fixedTime >= 0.0f ? m_options.fixedTime : 0.0f;
    m_previous     = m_current;
    m_blend        = 1.0f;
    m_displayMode  = static_cast<DisplayMode>(std::clamp(m_options.displayMode, 0, static_cast<int>(DisplayMode::Count) - 1));
    m_selectedBone = ResolveBone(m_character.skeleton, m_options.selectedBone);
    m_showSkeleton = m_options.showSkeleton;
    m_wireframe    = m_options.wireframe;
    m_showShadow   = m_options.showShadow;
    if (m_options.cameraYaw || m_options.cameraPitch || m_options.cameraDistance)
    {
        m_camera.SetYawPitchDistance(m_options.cameraYaw.value_or(m_camera.YawDegrees()),
                                     m_options.cameraPitch.value_or(m_camera.PitchDegrees()),
                                     m_options.cameraDistance.value_or(m_camera.Distance()));
    }

    char info[512];
    sprintf_s(info, "GPU: %s | MSAA: %ux | Debug layer: %s | Vertices: %zu | Triangles: %zu | Bones: %zu | Clips: %zu",
              WideToUtf8(m_renderer.AdapterName()).c_str(), m_renderer.SampleCount(),
              m_renderer.DebugLayerEnabled() ? "ON" : "OFF",
              m_character.vertices.size(), m_character.indices.size() / 3,
              m_character.skeleton.BoneCount(), m_character.clips.size());
    Log(info);

    m_lastTime    = NowSeconds();
    m_initialized = true;
}

void App::Tick()
{
    const double now       = NowSeconds();
    float        deltaTime = static_cast<float>(now - m_lastTime);
    m_lastTime             = now;

    // スクリーンショット撮影モードでは結果が毎回同じになるよう固定のステップで進める
    const bool capturing = !m_options.capturePath.empty();
    deltaTime            = capturing ? 1.0f / 60.0f : std::clamp(deltaTime, 0.0f, 0.1f);
    m_totalTime += deltaTime;

    UpdateAnimation(deltaTime);

    SceneParams scene;
    XMStoreFloat4x4(&scene.view, m_camera.ViewMatrix());
    const float aspect = static_cast<float>(m_renderer.Width()) / static_cast<float>(m_renderer.Height());
    XMStoreFloat4x4(&scene.projection, XMMatrixPerspectiveFovLH(kFovY, aspect, 0.05f, 100.0f));
    scene.cameraPosition = m_camera.Position();
    scene.time           = static_cast<float>(m_totalTime);
    scene.lightDirection = kLightDirection;
    scene.displayMode    = m_displayMode;
    scene.selectedBone   = m_selectedBone;
    scene.wireframe      = m_wireframe;
    scene.showShadow     = m_showShadow;
    scene.characterWorld = m_characterWorld;
    scene.skinMatrices   = &m_skinMatrices;
    scene.lines          = m_showSkeleton ? &m_lines : nullptr;

    if (capturing && m_frameCount + 1 >= std::max(1, m_options.captureFrames))
    {
        m_renderer.RequestScreenshot(m_options.capturePath);
    }

    m_renderer.Render(scene);
    ++m_frameCount;

    HandleScreenshotResult();
    FlushDebugMessages();
    UpdateWindowTitle(deltaTime);
}

void App::UpdateAnimation(float realDeltaTime)
{
    const auto& clips = m_character.clips;

    // 再生時刻を進める（一時停止中は止める）。クロスフェードは一時停止中も進める。
    const float animationDelta = m_paused ? 0.0f : realDeltaTime * m_playbackSpeed;
    m_current.time  = WrapTime(clips[m_current.clip], m_current.time + animationDelta);
    m_previous.time = WrapTime(clips[m_previous.clip], m_previous.time + animationDelta);
    m_blend         = std::min(1.0f, m_blend + realDeltaTime / kCrossFadeSeconds);
    if (m_options.fixedTime >= 0.0f)
    {
        m_current.time = m_options.fixedTime;
        m_blend        = 1.0f;
    }

    // 1) アニメーションクリップから今の時刻のローカルポーズを取り出す
    clips[m_current.clip].Sample(m_current.time, m_currentPose);
    if (m_blend < 1.0f)
    {
        // クロスフェード: 前のクリップのポーズから今のクリップのポーズへ滑らかに移る
        clips[m_previous.clip].Sample(m_previous.time, m_previousPose);
        const float t = m_blend * m_blend * (3.0f - 2.0f * m_blend);
        BlendPoses(m_previousPose, m_currentPose, t, m_pose);
    }
    else
    {
        m_pose = m_currentPose;
    }

    // 2) ローカルポーズ → 各ボーンのモデル空間行列
    // 3) モデル空間行列 → スキニング行列（これを GPU に渡して頂点シェーダーで頂点を変形する）
    const Skeleton& skeleton = m_character.skeleton;
    skeleton.ComputeModelMatrices(m_pose, m_modelMatrices);
    skeleton.ComputeSkinMatrices(m_modelMatrices, m_skinMatrices);

    if (m_showSkeleton)
    {
        BuildSkeletonLines();
    }
}

void App::BuildSkeletonLines()
{
    m_lines.clear();
    const Skeleton& skeleton = m_character.skeleton;
    const XMMATRIX  world    = XMLoadFloat4x4(&m_characterWorld);

    const auto addLine = [&](FXMVECTOR from, FXMVECTOR to, const XMFLOAT4& color)
    {
        LineVertex v0 = {};
        LineVertex v1 = {};
        XMStoreFloat3(&v0.position, from);
        XMStoreFloat3(&v1.position, to);
        v0.color = color;
        v1.color = color;
        m_lines.push_back(v0);
        m_lines.push_back(v1);
    };

    for (size_t i = 0; i < skeleton.BoneCount(); ++i)
    {
        const Bone&    bone        = skeleton.GetBone(i);
        const XMMATRIX boneToWorld = XMLoadFloat4x4(&m_modelMatrices[i]) * world;
        const XMVECTOR head        = XMVector3TransformCoord(XMVectorZero(), boneToWorld);
        const XMVECTOR tail        = XMVector3TransformCoord(XMLoadFloat3(&bone.tail), boneToWorld);

        // ボーン本体（ボーンウェイト表示と同じ色。選択中のボーンは黄色）
        const bool selected = static_cast<int>(i) == m_selectedBone;
        addLine(head, tail, selected ? XMFLOAT4(1.0f, 0.9f, 0.1f, 1.0f) : BoneDebugColor(static_cast<int>(i)));

        // ジョイントのローカル軸（X: 赤 / Y: 緑 / Z: 青）
        const float axis = selected ? 0.08f : 0.04f;
        addLine(head, XMVector3TransformCoord(XMVectorSet(axis, 0.0f, 0.0f, 0.0f), boneToWorld), { 1.0f, 0.15f, 0.1f, 1.0f });
        addLine(head, XMVector3TransformCoord(XMVectorSet(0.0f, axis, 0.0f, 0.0f), boneToWorld), { 0.2f, 1.0f, 0.2f, 1.0f });
        addLine(head, XMVector3TransformCoord(XMVectorSet(0.0f, 0.0f, axis, 0.0f), boneToWorld), { 0.2f, 0.4f, 1.0f, 1.0f });
    }
}

void App::UpdateWindowTitle(float realDeltaTime)
{
    m_fpsTimer += realDeltaTime;
    ++m_fpsFrames;
    if (m_fpsTimer >= 0.5f)
    {
        m_fps       = static_cast<float>(m_fpsFrames) / m_fpsTimer;
        m_fpsTimer  = 0.0f;
        m_fpsFrames = 0;
    }
    if (m_statusTimer > 0.0f)
    {
        m_statusTimer -= realDeltaTime;
        if (m_statusTimer <= 0.0f)
        {
            m_statusMessage.clear();
        }
    }

    m_titleTimer -= realDeltaTime;
    if (m_titleTimer > 0.0f)
    {
        return;
    }
    m_titleTimer = 0.25f;

    const AnimationClip& clip = m_character.clips[static_cast<size_t>(m_current.clip)];
    wchar_t buffer[512];
    swprintf_s(buffer, L"DX12 Skinning | [%d] %s  %.2f s  x%.2f%s | 表示: %s%s | ボーン: %s | %.0f FPS",
               m_current.clip, Utf8ToWide(clip.Name()).c_str(), m_current.time, m_playbackSpeed,
               m_paused ? L" (一時停止)" : L"", DisplayModeName(m_displayMode), m_wireframe ? L" + ワイヤー" : L"",
               Utf8ToWide(m_character.skeleton.GetBone(static_cast<size_t>(m_selectedBone)).name).c_str(), m_fps);
    std::wstring title = buffer;
    if (!m_statusMessage.empty())
    {
        title += L" | " + m_statusMessage;
    }
    title += L" | F1: ヘルプ";
    SetWindowTextW(m_hwnd, title.c_str());
}

void App::OnResize(UINT width, UINT height)
{
    if (m_initialized)
    {
        m_renderer.Resize(width, height);
    }
}

void App::OnKeyDown(WPARAM key, bool shift)
{
    switch (key)
    {
    case VK_ESCAPE:
        m_quit = true;
        break;
    case '0': case '1': case '2': case '3':
        ChangeClip(static_cast<int>(key - '0'));
        break;
    case VK_NUMPAD0: case VK_NUMPAD1: case VK_NUMPAD2: case VK_NUMPAD3:
        ChangeClip(static_cast<int>(key - VK_NUMPAD0));
        break;
    case VK_SPACE:
        m_paused = !m_paused;
        break;
    case VK_LEFT:
    case VK_RIGHT:
        if (m_paused)
        {
            const AnimationClip& clip = m_character.clips[static_cast<size_t>(m_current.clip)];
            m_current.time = WrapTime(clip, m_current.time + (key == VK_RIGHT ? kFrameStep : -kFrameStep));
            m_blend        = 1.0f;
        }
        break;
    case VK_UP:
    case VK_DOWN:
        m_speedIndex    = std::clamp(m_speedIndex + (key == VK_UP ? 1 : -1), 0, static_cast<int>(std::size(kPlaybackSpeeds)) - 1);
        m_playbackSpeed = kPlaybackSpeeds[m_speedIndex];
        break;
    case 'V':
    {
        const int count = static_cast<int>(DisplayMode::Count);
        const int mode  = static_cast<int>(m_displayMode) + (shift ? -1 : 1);
        m_displayMode   = static_cast<DisplayMode>((mode + count) % count);
        break;
    }
    case 'Q':
        SelectBone(-1);
        break;
    case 'E':
        SelectBone(+1);
        break;
    case 'B':
        m_showSkeleton = !m_showSkeleton;
        break;
    case 'W':
        m_wireframe = !m_wireframe;
        break;
    case 'S':
        m_showShadow = !m_showShadow;
        break;
    case 'R':
        m_camera.Reset();
        break;
    case 'P':
        TakeScreenshot();
        break;
    case 'H':
    case VK_F1:
        ShowHelp();
        break;
    default:
        return;
    }
    m_titleTimer = 0.0f; // すぐにタイトルを更新する
}

void App::OnMouseDown(int x, int y)
{
    m_lastMouse = { x, y };
}

void App::OnMouseMove(int x, int y, WPARAM buttons)
{
    const int dx = x - m_lastMouse.x;
    const int dy = y - m_lastMouse.y;
    m_lastMouse  = { x, y };

    if (buttons & MK_LBUTTON)
    {
        m_camera.Rotate(static_cast<float>(dx) * 0.008f, static_cast<float>(dy) * 0.008f);
    }
    else if (buttons & (MK_RBUTTON | MK_MBUTTON))
    {
        m_camera.Pan(static_cast<float>(dx), static_cast<float>(dy), kFovY, static_cast<float>(m_renderer.Height()));
    }
}

void App::OnMouseWheel(int delta)
{
    m_camera.Zoom(std::pow(0.88f, static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA)));
}

void App::ChangeClip(int clip)
{
    if (clip < 0 || clip >= static_cast<int>(m_character.clips.size()) || clip == m_current.clip)
    {
        return;
    }
    // 今の再生状態を「前のクリップ」としてクロスフェードを始める
    m_previous = m_current;
    m_current  = { clip, 0.0f };
    m_blend    = 0.0f;
}

void App::SelectBone(int delta)
{
    const int count = static_cast<int>(m_character.skeleton.BoneCount());
    m_selectedBone  = (m_selectedBone + delta + count) % count;
}

void App::ShowHelp()
{
    MessageBoxW(m_hwnd, kHelpText, L"DX12 Skinning - 操作方法", MB_OK | MB_ICONINFORMATION);
    m_lastTime = NowSeconds(); // ダイアログを開いていた時間を飛ばす
}

void App::TakeScreenshot()
{
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    wchar_t name[64];
    swprintf_s(name, L"screenshot_%04u%02u%02u_%02u%02u%02u.png",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);

    wchar_t fullPath[MAX_PATH];
    const DWORD length = GetFullPathNameW(name, MAX_PATH, fullPath, nullptr);
    m_renderer.RequestScreenshot((length > 0 && length < MAX_PATH) ? fullPath : name);
}

void App::HandleScreenshotResult()
{
    bool         succeeded = false;
    std::wstring message;
    if (!m_renderer.PopScreenshotResult(succeeded, message))
    {
        return;
    }

    m_statusMessage = succeeded ? L"保存しました: " + message : L"スクリーンショットの保存に失敗: " + message;
    m_statusTimer   = 4.0f;
    m_titleTimer    = 0.0f;
    Log(WideToUtf8(m_statusMessage));

    if (!m_options.capturePath.empty())
    {
        m_quit     = true;
        m_exitCode = succeeded ? 0 : 2;
    }
}

void App::FlushDebugMessages()
{
    // デバッグレイヤーのメッセージは VS の出力ウィンドウにも出るので、ここではログファイルにだけ書く
    for (const std::string& message : m_renderer.DrainDebugMessages())
    {
        if (m_log)
        {
            fprintf(m_log, "%s\n", message.c_str());
            fflush(m_log);
        }
    }
}
