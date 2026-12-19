#pragma once

// =============================================================================
// Direct3D 12 レンダラー
//
//  - デバイス / スワップチェーン / コマンドキュー / フェンス
//  - フレームリソース（コマンドアロケーター + 常時マップしたアップロードバッファ）のダブルバッファリング
//  - ルートシグネチャ（ルート CBV x3）とパイプラインステート
//  - 4x MSAA（非対応なら 1x）と sRGB レンダーターゲット
//  - 描画: 地面 → 平面投影の影 → スキンメッシュ → スケルトンの線
// =============================================================================

#include "Common.h"
#include "MeshBuilder.h"

#include <string>
#include <vector>

// 表示モード（HLSL 側の DISPLAY_* と一致させる）
enum class DisplayMode : uint32_t
{
    Shaded             = 0, // 通常のシェーディング
    BoneWeights        = 1, // ボーンごとの色をウェイトで混ぜて表示
    SelectedBoneWeight = 2, // 選択したボーンのウェイトをヒートマップで表示
    Normals            = 3, // スキニング後の法線
    Count
};

// スケルトン表示用の線分の頂点（ワールド空間）
struct LineVertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT4 color;
};

// 1 フレームの描画に必要な情報
struct SceneParams
{
    DirectX::XMFLOAT4X4 view = {};
    DirectX::XMFLOAT4X4 projection = {};
    DirectX::XMFLOAT3   cameraPosition = {};
    float               time = 0.0f;
    DirectX::XMFLOAT3   lightDirection = { 0.0f, -1.0f, 0.0f }; // 光が進む向き
    DisplayMode         displayMode = DisplayMode::Shaded;
    int                 selectedBone = 0;
    bool                wireframe = false;
    bool                showShadow = true;
    DirectX::XMFLOAT4X4 characterWorld = {};
    const std::vector<DirectX::XMFLOAT4X4>* skinMatrices = nullptr; // スキニング行列（モデル空間）
    const std::vector<LineVertex>*          lines = nullptr;        // スケルトンの線分（2 頂点で 1 本）
};

class Renderer
{
public:
    static constexpr UINT kFrameCount = 2;  // CPU と GPU を並行させるフレーム数（= バックバッファ数）
    static constexpr UINT kMaxBones   = 64; // シェーダーの MAX_BONES と一致させる

    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void Initialize(HWND hwnd, UINT width, UINT height, bool useWarp);
    void SetCharacterMesh(const std::vector<SkinnedVertex>& vertices, const std::vector<uint32_t>& indices);
    void Resize(UINT width, UINT height);
    void Render(const SceneParams& scene);

    // 次の Render() の結果を PNG に保存する。結果は PopScreenshotResult() で受け取る。
    void RequestScreenshot(const std::wstring& path);
    bool PopScreenshotResult(bool& succeeded, std::wstring& message);

    // デバッグレイヤーのメッセージ（警告以上）を取り出す。Release ビルドでは常に空。
    std::vector<std::string> DrainDebugMessages();

    // GPU の処理がすべて終わるまで待つ。
    void WaitForGpu() noexcept;

    UINT                Width() const { return m_width; }
    UINT                Height() const { return m_height; }
    UINT                SampleCount() const { return m_sampleCount; }
    const std::wstring& AdapterName() const { return m_adapterName; }
    // D3D12 デバッグレイヤーが有効か（Debug ビルドかつグラフィックス ツールが入っている場合のみ true）
    bool DebugLayerEnabled() const
    {
#if defined(_DEBUG)
        return m_infoQueue != nullptr;
#else
        return false;
#endif
    }

private:
    struct FrameResource
    {
        ComPtr<ID3D12CommandAllocator> commandAllocator;
        ComPtr<ID3D12Resource>         uploadBuffer; // 定数バッファと動的頂点用（常時マップ）
        uint8_t*                       uploadCpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS      uploadGpu = 0;
        UINT                           uploadOffset = 0;
        UINT64                         fenceValue = 0; // このフレームの GPU 処理完了を示すフェンス値
    };

    void CreateDevice(bool useWarp);
    void CreateRootSignature();
    void CreatePipelineStates();
    void CreateGroundMesh();
    void CreateWindowSizeDependentResources();
    ComPtr<ID3D12Resource> CreateStaticBuffer(const void* data, UINT64 size, D3D12_RESOURCE_STATES finalState);

    D3D12_GPU_VIRTUAL_ADDRESS Upload(FrameResource& frame, const void* data, UINT size, UINT alignment);
    template <typename T>
    D3D12_GPU_VIRTUAL_ADDRESS UploadConstants(FrameResource& frame, const T& constants)
    {
        // ルート CBV のアドレスは 256 バイト境界に揃える必要がある
        return Upload(frame, &constants, sizeof(T), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    }

    void RecordScreenshotCopy(ID3D12Resource* backBuffer);
    void SaveScreenshot();
    void MoveToNextFrame();
    void WaitForFenceValue(UINT64 value) noexcept;

    D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle(UINT index) const;
    D3D12_CPU_DESCRIPTOR_HANDLE DsvHandle() const;

    HWND         m_hwnd = nullptr;
    UINT         m_width = 1;
    UINT         m_height = 1;
    UINT         m_sampleCount = 1;
    std::wstring m_adapterName;

    ComPtr<IDXGIFactory4>             m_factory;
    ComPtr<ID3D12Device>              m_device;
    ComPtr<ID3D12CommandQueue>        m_commandQueue;
    ComPtr<IDXGISwapChain3>           m_swapChain;
    ComPtr<ID3D12GraphicsCommandList> m_commandList;
    ComPtr<ID3D12DescriptorHeap>      m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap>      m_dsvHeap;
    UINT                              m_rtvDescriptorSize = 0;
    ComPtr<ID3D12Resource>            m_backBuffers[kFrameCount];
    ComPtr<ID3D12Resource>            m_msaaRenderTarget;
    ComPtr<ID3D12Resource>            m_depthStencil;

    FrameResource       m_frames[kFrameCount];
    UINT                m_frameIndex = 0;
    ComPtr<ID3D12Fence> m_fence;
    UINT64              m_nextFenceValue = 1;
    HANDLE              m_fenceEvent = nullptr;

    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12PipelineState> m_psoSkinned;
    ComPtr<ID3D12PipelineState> m_psoSkinnedWireframe;
    ComPtr<ID3D12PipelineState> m_psoShadow;
    ComPtr<ID3D12PipelineState> m_psoGround;
    ComPtr<ID3D12PipelineState> m_psoLine;

    ComPtr<ID3D12Resource>   m_characterVertexBuffer;
    ComPtr<ID3D12Resource>   m_characterIndexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_characterVbv = {};
    D3D12_INDEX_BUFFER_VIEW  m_characterIbv = {};
    UINT                     m_characterIndexCount = 0;

    ComPtr<ID3D12Resource>   m_groundVertexBuffer;
    ComPtr<ID3D12Resource>   m_groundIndexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_groundVbv = {};
    D3D12_INDEX_BUFFER_VIEW  m_groundIbv = {};

    // スクリーンショット
    std::wstring                       m_screenshotPath;
    bool                               m_screenshotPending = false;
    ComPtr<ID3D12Resource>             m_readbackBuffer;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_readbackFootprint = {};
    UINT64                             m_readbackBytes     = 0; // コピーされるバイト数（最終行は RowPitch まで埋まらない）
    bool                               m_hasScreenshotResult = false;
    bool                               m_screenshotSucceeded = false;
    std::wstring                       m_screenshotMessage;

#if defined(_DEBUG)
    ComPtr<ID3D12InfoQueue> m_infoQueue;
#endif
};
