#pragma once

// =============================================================================
// アプリケーション本体: 入力・アニメーション再生・カメラ・描画の呼び出し
// =============================================================================

#include "Camera.h"
#include "Character.h"
#include "Renderer.h"

#include <optional>
#include <string>
#include <vector>

// コマンドライン引数で指定できる設定
struct AppOptions
{
    UINT                 width = 1280;
    UINT                 height = 720;
    bool                 useWarp = false;
    int                  clip = 1;          // 0: バインドポーズ, 1: 歩く, 2: 手を振る, 3: ジャンピングジャック
    float                fixedTime = -1.0f; // 0 以上ならアニメーション時刻をその値に固定する
    int                  displayMode = 0;
    std::wstring         selectedBone = L"LeftUpperArm"; // ボーン名または番号
    bool                 showSkeleton = false;
    bool                 wireframe = false;
    bool                 showShadow = true;
    std::optional<float> cameraYaw;
    std::optional<float> cameraPitch;
    std::optional<float> cameraDistance;
    std::wstring         capturePath;       // 指定するとスクリーンショットを保存して終了する
    int                  captureFrames = 5; // スクリーンショットを撮るまでに描画するフレーム数
    std::wstring         logPath;           // デバッグレイヤーのメッセージなどを書き出すファイル
};

class App
{
public:
    explicit App(const AppOptions& options);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    void Initialize(HWND hwnd);
    void Tick();

    void OnResize(UINT width, UINT height);
    void OnKeyDown(WPARAM key, bool shift);
    void OnMouseDown(int x, int y);
    void OnMouseMove(int x, int y, WPARAM buttons);
    void OnMouseWheel(int delta);

    bool ShouldQuit() const { return m_quit; }
    int  ExitCode() const { return m_exitCode; }

    void Log(const std::string& text);

    // D3D12 デバッグレイヤーの警告・エラーをログファイルへ書き出す（Debug ビルドのみ）
    void FlushDebugMessages();

private:
    struct PlaybackState
    {
        int   clip = 0;
        float time = 0.0f;
    };

    void UpdateAnimation(float realDeltaTime);
    void BuildSkeletonLines();
    void UpdateWindowTitle(float realDeltaTime);
    void ChangeClip(int clip);
    void SelectBone(int delta);
    void ShowHelp();
    void TakeScreenshot();
    void HandleScreenshotResult();

    AppOptions     m_options;
    HWND           m_hwnd = nullptr;
    bool           m_initialized = false;
    bool           m_quit = false;
    int            m_exitCode = 0;
    FILE*          m_log = nullptr;

    Renderer       m_renderer;
    CharacterModel m_character;
    OrbitCamera    m_camera;

    // アニメーション再生（クロスフェード中は previous → current へ混ぜる）
    PlaybackState  m_current;
    PlaybackState  m_previous;
    float          m_blend = 1.0f;
    int            m_speedIndex = 4;
    float          m_playbackSpeed = 1.0f;
    bool           m_paused = false;

    Pose                             m_currentPose;
    Pose                             m_previousPose;
    Pose                             m_pose;
    std::vector<DirectX::XMFLOAT4X4> m_modelMatrices; // 各ボーンのモデル空間行列
    std::vector<DirectX::XMFLOAT4X4> m_skinMatrices;  // GPU に渡すスキニング行列
    std::vector<LineVertex>          m_lines;
    DirectX::XMFLOAT4X4              m_characterWorld = {};

    // 表示設定
    DisplayMode m_displayMode = DisplayMode::Shaded;
    int         m_selectedBone = 0;
    bool        m_showSkeleton = false;
    bool        m_wireframe = false;
    bool        m_showShadow = true;

    // 時間・入力
    double m_lastTime = 0.0;
    double m_totalTime = 0.0;
    int    m_frameCount = 0;
    float  m_fpsTimer = 0.0f;
    int    m_fpsFrames = 0;
    float  m_fps = 0.0f;
    float  m_titleTimer = 0.0f;
    POINT  m_lastMouse = {};

    std::wstring m_statusMessage;
    float        m_statusTimer = 0.0f;
};
