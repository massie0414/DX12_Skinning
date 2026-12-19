#include "Renderer.h"

#include "Screenshot.h"

#include <algorithm>
#include <cstring>

// ビルド時に HLSL からコンパイルされたシェーダー（dxc が生成するバイト配列のヘッダー）。
// 出力先は $(IntDir)Shaders\ で、vcxproj のインクルードディレクトリに追加してある。
#include "SkinnedVS.h"
#include "MeshPS.h"
#include "ShadowPS.h"
#include "GroundVS.h"
#include "GroundPS.h"
#include "LineVS.h"
#include "LinePS.h"

using namespace DirectX;

namespace
{
    constexpr DXGI_FORMAT kSwapChainFormat    = DXGI_FORMAT_R8G8B8A8_UNORM;
    constexpr DXGI_FORMAT kRenderTargetFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; // ガンマ補正のため sRGB で書き込む
    constexpr DXGI_FORMAT kDepthStencilFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;  // 影の二重描画防止にステンシルを使う
    constexpr UINT        kUploadBufferSize   = 256 * 1024;
    constexpr UINT        kMaxLineVertices    = 2048;

    // 背景色（線形空間）。遠くの地面を溶け込ませるフォグの色にも使う。
    constexpr float kClearColor[4] = { 0.045f, 0.055f, 0.075f, 1.0f };

    // ---- 定数バッファ（HLSL の Common.hlsli と同じレイアウトにする） ----
    struct FrameConstants // b0
    {
        XMFLOAT4X4 viewProjection;
        XMFLOAT3   cameraPosition;
        float      time;
        XMFLOAT3   lightDirection;
        uint32_t   displayMode;
        XMFLOAT3   lightColor;
        int32_t    selectedBone;
        XMFLOAT3   skyColor;
        float      padding0;
        XMFLOAT3   groundColor;
        float      padding1;
        XMFLOAT3   fogColor;
        float      fogDensity;
    };

    struct ObjectConstants // b1
    {
        XMFLOAT4X4 world;
        XMFLOAT4   color;
    };

    struct BoneConstants // b2
    {
        XMFLOAT4X4 bones[Renderer::kMaxBones];
    };

    static_assert(sizeof(FrameConstants) % 16 == 0, "定数バッファのサイズは 16 バイトの倍数にする");
    static_assert(sizeof(ObjectConstants) % 16 == 0, "定数バッファのサイズは 16 バイトの倍数にする");
    static_assert(sizeof(LineVertex) == 28, "LineVertex のレイアウトが入力レイアウトと一致しない");
    static_assert(sizeof(SkinnedVertex) == 56, "SkinnedVertex のレイアウトが入力レイアウトと一致しない");

    struct GroundVertex
    {
        XMFLOAT3 position;
    };

    // ---- d3dx12.h の代わりの小さなヘルパー ----
    UINT AlignUp(UINT value, UINT alignment)
    {
        return (value + alignment - 1) & ~(alignment - 1);
    }

    D3D12_HEAP_PROPERTIES HeapProperties(D3D12_HEAP_TYPE type)
    {
        D3D12_HEAP_PROPERTIES properties = {};
        properties.Type                 = type;
        properties.CPUPageProperty      = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        properties.CreationNodeMask     = 1;
        properties.VisibleNodeMask      = 1;
        return properties;
    }

    D3D12_RESOURCE_DESC BufferDesc(UINT64 size)
    {
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width            = size;
        desc.Height           = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels        = 1;
        desc.Format           = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags            = D3D12_RESOURCE_FLAG_NONE;
        return desc;
    }

    D3D12_RESOURCE_DESC Texture2DDesc(DXGI_FORMAT format, UINT width, UINT height, UINT sampleCount,
                                      D3D12_RESOURCE_FLAGS flags)
    {
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width            = width;
        desc.Height           = height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels        = 1;
        desc.Format           = format;
        desc.SampleDesc.Count = sampleCount;
        desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags            = flags;
        return desc;
    }

    D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                      D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        barrier.Transition.pResource   = resource;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter  = after;
        return barrier;
    }

    template <size_t N>
    D3D12_SHADER_BYTECODE Bytecode(const unsigned char (&code)[N])
    {
        return { code, N };
    }

    D3D12_RASTERIZER_DESC DefaultRasterizer(UINT sampleCount)
    {
        D3D12_RASTERIZER_DESC desc = {};
        desc.FillMode              = D3D12_FILL_MODE_SOLID;
        desc.CullMode              = D3D12_CULL_MODE_BACK;
        desc.FrontCounterClockwise = FALSE; // 時計回りが表
        desc.DepthBias             = D3D12_DEFAULT_DEPTH_BIAS;
        desc.DepthBiasClamp        = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
        desc.SlopeScaledDepthBias  = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
        desc.DepthClipEnable       = TRUE;
        desc.MultisampleEnable     = sampleCount > 1 ? TRUE : FALSE;
        desc.AntialiasedLineEnable = FALSE;
        desc.ForcedSampleCount     = 0;
        desc.ConservativeRaster    = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
        return desc;
    }

    D3D12_BLEND_DESC OpaqueBlend()
    {
        D3D12_BLEND_DESC desc = {};
        desc.AlphaToCoverageEnable  = FALSE;
        desc.IndependentBlendEnable = FALSE;
        for (D3D12_RENDER_TARGET_BLEND_DESC& target : desc.RenderTarget)
        {
            target.BlendEnable           = FALSE;
            target.LogicOpEnable         = FALSE;
            target.SrcBlend              = D3D12_BLEND_ONE;
            target.DestBlend             = D3D12_BLEND_ZERO;
            target.BlendOp               = D3D12_BLEND_OP_ADD;
            target.SrcBlendAlpha         = D3D12_BLEND_ONE;
            target.DestBlendAlpha        = D3D12_BLEND_ZERO;
            target.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
            target.LogicOp               = D3D12_LOGIC_OP_NOOP;
            target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        return desc;
    }

    D3D12_DEPTH_STENCIL_DESC DefaultDepthStencil()
    {
        D3D12_DEPTH_STENCIL_DESC desc = {};
        desc.DepthEnable      = TRUE;
        desc.DepthWriteMask   = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthFunc        = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.StencilEnable    = FALSE;
        desc.StencilReadMask  = D3D12_DEFAULT_STENCIL_READ_MASK;
        desc.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
        desc.FrontFace        = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
        desc.BackFace         = desc.FrontFace;
        return desc;
    }
} // namespace

// =============================================================================
// 初期化
// =============================================================================

Renderer::~Renderer()
{
    WaitForGpu();
    if (m_fenceEvent)
    {
        CloseHandle(m_fenceEvent);
    }
}

void Renderer::Initialize(HWND hwnd, UINT width, UINT height, bool useWarp)
{
    m_hwnd   = hwnd;
    m_width  = std::max(1u, width);
    m_height = std::max(1u, height);

    CreateDevice(useWarp);

    // ---- コマンドキュー ----
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type  = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    THROW_IF_FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));

    // ---- スワップチェーン（フリップモデル）----
    // フリップモデルのスワップチェーンは sRGB フォーマットを指定できないので UNORM で作り、
    // レンダーターゲットビューを sRGB にして書き込む。
    DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
    swapChainDesc.Width            = m_width;
    swapChainDesc.Height           = m_height;
    swapChainDesc.Format           = kSwapChainFormat;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.BufferCount      = kFrameCount;
    swapChainDesc.Scaling          = DXGI_SCALING_STRETCH;
    swapChainDesc.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapChainDesc.AlphaMode        = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swapChain;
    THROW_IF_FAILED(m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), hwnd, &swapChainDesc,
                                                      nullptr, nullptr, &swapChain));
    THROW_IF_FAILED(m_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER));
    THROW_IF_FAILED(swapChain.As(&m_swapChain));
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    // ---- ディスクリプタヒープ（RTV: バックバッファ数 + MSAA 用 1、DSV: 1）----
    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
    rtvHeapDesc.NumDescriptors = kFrameCount + 1;
    rtvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap)));
    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
    dsvHeapDesc.NumDescriptors = 1;
    dsvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap)));

    // ---- MSAA のサンプル数（4x → 2x → 1x の順に対応を調べる）----
    m_sampleCount = 1;
    for (UINT count : { 4u, 2u })
    {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS color = {};
        color.Format      = kRenderTargetFormat;
        color.SampleCount = count;
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS depth = {};
        depth.Format      = kDepthStencilFormat;
        depth.SampleCount = count;
        if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &color, sizeof(color))) &&
            SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &depth, sizeof(depth))) &&
            color.NumQualityLevels > 0 && depth.NumQualityLevels > 0)
        {
            m_sampleCount = count;
            break;
        }
    }

    // ---- フレームリソース ----
    for (FrameResource& frame : m_frames)
    {
        THROW_IF_FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                         IID_PPV_ARGS(&frame.commandAllocator)));

        const D3D12_HEAP_PROPERTIES uploadHeap = HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
        const D3D12_RESOURCE_DESC   desc       = BufferDesc(kUploadBufferSize);
        THROW_IF_FAILED(m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                          D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                          IID_PPV_ARGS(&frame.uploadBuffer)));
        // アップロードヒープは作成後ずっとマップしたままで良い（CPU からは書き込むだけ）
        const D3D12_RANGE noRead = { 0, 0 };
        THROW_IF_FAILED(frame.uploadBuffer->Map(0, &noRead, reinterpret_cast<void**>(&frame.uploadCpu)));
        frame.uploadGpu = frame.uploadBuffer->GetGPUVirtualAddress();
    }

    THROW_IF_FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                m_frames[m_frameIndex].commandAllocator.Get(), nullptr,
                                                IID_PPV_ARGS(&m_commandList)));
    THROW_IF_FAILED(m_commandList->Close());

    // ---- フェンス ----
    THROW_IF_FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent)
    {
        THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
    }

    CreateRootSignature();
    CreatePipelineStates();
    CreateGroundMesh();
    CreateWindowSizeDependentResources();
}

void Renderer::CreateDevice(bool useWarp)
{
    UINT factoryFlags = 0;
#if defined(_DEBUG)
    // デバッグレイヤー（Windows の「グラフィックス ツール」が入っていれば使える）
    {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
#endif
    if (FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory))))
    {
        THROW_IF_FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&m_factory)));
    }

    const auto tryCreate = [&](IDXGIAdapter1* adapter) -> bool
    {
        DXGI_ADAPTER_DESC1 desc = {};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
        {
            return false; // ソフトウェアアダプターはここでは使わない（WARP は後で明示的に使う）
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
        {
            m_adapterName = desc.Description;
            return true;
        }
        return false;
    };

    if (!useWarp)
    {
        // 高性能な GPU を優先して選ぶ
        ComPtr<IDXGIFactory6> factory6;
        if (SUCCEEDED(m_factory.As(&factory6)))
        {
            ComPtr<IDXGIAdapter1> adapter;
            for (UINT i = 0; factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                   IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                if (tryCreate(adapter.Get()))
                {
                    break;
                }
                adapter.Reset();
            }
        }
        if (!m_device)
        {
            ComPtr<IDXGIAdapter1> adapter;
            for (UINT i = 0; m_factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                if (tryCreate(adapter.Get()))
                {
                    break;
                }
                adapter.Reset();
            }
        }
    }

    if (!m_device)
    {
        // ハードウェアが使えなければソフトウェアラスタライザー (WARP) を使う
        ComPtr<IDXGIAdapter> warp;
        THROW_IF_FAILED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
        THROW_IF_FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
        m_adapterName = L"Microsoft Basic Render Driver (WARP)";
    }

    // シェーダーは Shader Model 6.0 (DXIL) でビルドしている
    D3D12_FEATURE_DATA_SHADER_MODEL shaderModel = { D3D_SHADER_MODEL_6_0 };
    if (FAILED(m_device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel))) ||
        shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_0)
    {
        throw std::runtime_error("この GPU / ドライバーは Shader Model 6.0 に対応していません。");
    }

#if defined(_DEBUG)
    if (SUCCEEDED(m_device.As(&m_infoQueue)) && IsDebuggerPresent())
    {
        // デバッガー接続時はエラーで停止させる
        m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
        m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
    }
#endif
}

void Renderer::CreateRootSignature()
{
    // ルートパラメーター: すべてルート CBV（ディスクリプタヒープ不要で一番簡単）
    //   0: b0 フレーム定数（カメラ・ライト・表示モード）
    //   1: b1 オブジェクト定数（ワールド行列・色）
    //   2: b2 ボーン行列パレット（スキニング行列 × 64）
    D3D12_ROOT_PARAMETER parameters[3] = {};
    for (UINT i = 0; i < 3; ++i)
    {
        parameters[i].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[i].Descriptor.ShaderRegister = i;
        parameters[i].Descriptor.RegisterSpace  = 0;
        parameters[i].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
    }

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = _countof(parameters);
    desc.pParameters   = parameters;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
    if (FAILED(hr))
    {
        std::string message = "ルートシグネチャのシリアライズに失敗しました。";
        if (error)
        {
            message += "\n";
            message += static_cast<const char*>(error->GetBufferPointer());
        }
        throw std::runtime_error(message);
    }
    THROW_IF_FAILED(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                  IID_PPV_ARGS(&m_rootSignature)));
}

void Renderer::CreatePipelineStates()
{
    // スキンメッシュの頂点レイアウト。BLENDINDICES / BLENDWEIGHT がスキニング用の情報。
    const D3D12_INPUT_ELEMENT_DESC skinnedLayout[] = {
        { "POSITION",     0, DXGI_FORMAT_R32G32B32_FLOAT,    0, offsetof(SkinnedVertex, position),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL",       0, DXGI_FORMAT_R32G32B32_FLOAT,    0, offsetof(SkinnedVertex, normal),      D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",        0, DXGI_FORMAT_R32G32B32_FLOAT,    0, offsetof(SkinnedVertex, color),       D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT,      0, offsetof(SkinnedVertex, boneIndices), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "BLENDWEIGHT",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(SkinnedVertex, boneWeights), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    const D3D12_INPUT_ELEMENT_DESC groundLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    const D3D12_INPUT_ELEMENT_DESC lineLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, offsetof(LineVertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(LineVertex, color),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC base = {};
    base.pRootSignature        = m_rootSignature.Get();
    base.RasterizerState       = DefaultRasterizer(m_sampleCount);
    base.BlendState            = OpaqueBlend();
    base.DepthStencilState     = DefaultDepthStencil();
    base.SampleMask            = UINT_MAX;
    base.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    base.NumRenderTargets      = 1;
    base.RTVFormats[0]         = kRenderTargetFormat;
    base.DSVFormat             = kDepthStencilFormat;
    base.SampleDesc.Count      = m_sampleCount;

    // ---- スキンメッシュ ----
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = base;
    desc.InputLayout = { skinnedLayout, _countof(skinnedLayout) };
    desc.VS          = Bytecode(g_SkinnedVS);
    desc.PS          = Bytecode(g_MeshPS);
    THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_psoSkinned)));

    // ---- スキンメッシュ（ワイヤーフレーム）----
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_WIREFRAME;
    THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_psoSkinnedWireframe)));

    // ---- 平面投影シャドウ ----
    // スキニングした体を地面に押しつぶして半透明の黒で描く。
    // ステンシルで「1 ピクセル 1 回だけ」描くようにして、重なった部分が濃くならないようにする。
    desc = base;
    desc.InputLayout              = { skinnedLayout, _countof(skinnedLayout) };
    desc.VS                       = Bytecode(g_SkinnedVS);
    desc.PS                       = Bytecode(g_ShadowPS);
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    {
        D3D12_RENDER_TARGET_BLEND_DESC& blend = desc.BlendState.RenderTarget[0];
        blend.BlendEnable    = TRUE;
        blend.SrcBlend       = D3D12_BLEND_SRC_ALPHA;
        blend.DestBlend      = D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp        = D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha  = D3D12_BLEND_ZERO;
        blend.DestBlendAlpha = D3D12_BLEND_ONE;
        blend.BlendOpAlpha   = D3D12_BLEND_OP_ADD;
    }
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    desc.DepthStencilState.StencilEnable  = TRUE;
    desc.DepthStencilState.FrontFace      = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                              D3D12_STENCIL_OP_INCR_SAT, D3D12_COMPARISON_FUNC_EQUAL };
    desc.DepthStencilState.BackFace       = desc.DepthStencilState.FrontFace;
    THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_psoShadow)));

    // ---- 地面 ----
    desc = base;
    desc.InputLayout              = { groundLayout, _countof(groundLayout) };
    desc.VS                       = Bytecode(g_GroundVS);
    desc.PS                       = Bytecode(g_GroundPS);
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_psoGround)));

    // ---- スケルトンの線（深度テストなしで常に手前に描く）----
    desc = base;
    desc.InputLayout                      = { lineLayout, _countof(lineLayout) };
    desc.VS                               = Bytecode(g_LineVS);
    desc.PS                               = Bytecode(g_LinePS);
    desc.PrimitiveTopologyType            = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
    desc.RasterizerState.CullMode         = D3D12_CULL_MODE_NONE;
    desc.DepthStencilState.DepthEnable    = FALSE;
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_psoLine)));
}

void Renderer::CreateGroundMesh()
{
    constexpr float kHalfSize = 30.0f;
    const GroundVertex vertices[] = {
        { { -kHalfSize, 0.0f, -kHalfSize } },
        { { -kHalfSize, 0.0f,  kHalfSize } },
        { {  kHalfSize, 0.0f,  kHalfSize } },
        { {  kHalfSize, 0.0f, -kHalfSize } },
    };
    const uint16_t indices[] = { 0, 1, 2, 0, 2, 3 };

    m_groundVertexBuffer = CreateStaticBuffer(vertices, sizeof(vertices), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    m_groundIndexBuffer  = CreateStaticBuffer(indices, sizeof(indices), D3D12_RESOURCE_STATE_INDEX_BUFFER);

    m_groundVbv.BufferLocation = m_groundVertexBuffer->GetGPUVirtualAddress();
    m_groundVbv.SizeInBytes    = sizeof(vertices);
    m_groundVbv.StrideInBytes  = sizeof(GroundVertex);
    m_groundIbv.BufferLocation = m_groundIndexBuffer->GetGPUVirtualAddress();
    m_groundIbv.SizeInBytes    = sizeof(indices);
    m_groundIbv.Format         = DXGI_FORMAT_R16_UINT;
}

void Renderer::SetCharacterMesh(const std::vector<SkinnedVertex>& vertices, const std::vector<uint32_t>& indices)
{
    WaitForGpu();

    const UINT vertexBytes = static_cast<UINT>(vertices.size() * sizeof(SkinnedVertex));
    const UINT indexBytes  = static_cast<UINT>(indices.size() * sizeof(uint32_t));
    m_characterVertexBuffer = CreateStaticBuffer(vertices.data(), vertexBytes, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    m_characterIndexBuffer  = CreateStaticBuffer(indices.data(), indexBytes, D3D12_RESOURCE_STATE_INDEX_BUFFER);

    m_characterVbv.BufferLocation = m_characterVertexBuffer->GetGPUVirtualAddress();
    m_characterVbv.SizeInBytes    = vertexBytes;
    m_characterVbv.StrideInBytes  = sizeof(SkinnedVertex);
    m_characterIbv.BufferLocation = m_characterIndexBuffer->GetGPUVirtualAddress();
    m_characterIbv.SizeInBytes    = indexBytes;
    m_characterIbv.Format         = DXGI_FORMAT_R32_UINT;
    m_characterIndexCount         = static_cast<UINT>(indices.size());
}

ComPtr<ID3D12Resource> Renderer::CreateStaticBuffer(const void* data, UINT64 size, D3D12_RESOURCE_STATES finalState)
{
    // GPU 専用メモリ（DEFAULT ヒープ）のバッファを作り、アップロードヒープ経由でコピーする。
    const D3D12_HEAP_PROPERTIES defaultHeap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_HEAP_PROPERTIES uploadHeap  = HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC   desc        = BufferDesc(size);

    ComPtr<ID3D12Resource> buffer;
    ComPtr<ID3D12Resource> staging;
    THROW_IF_FAILED(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&buffer)));
    THROW_IF_FAILED(m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&staging)));

    void*             mapped = nullptr;
    const D3D12_RANGE noRead = { 0, 0 };
    THROW_IF_FAILED(staging->Map(0, &noRead, &mapped));
    std::memcpy(mapped, data, static_cast<size_t>(size));
    staging->Unmap(0, nullptr);

    // 初期化時だけ使うので、コピーを記録して実行し、完了まで待ってしまう。
    WaitForGpu();
    FrameResource& frame = m_frames[m_frameIndex];
    THROW_IF_FAILED(frame.commandAllocator->Reset());
    THROW_IF_FAILED(m_commandList->Reset(frame.commandAllocator.Get(), nullptr));

    const D3D12_RESOURCE_BARRIER toCopyDest = Transition(buffer.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    m_commandList->ResourceBarrier(1, &toCopyDest);
    m_commandList->CopyBufferRegion(buffer.Get(), 0, staging.Get(), 0, size);
    const D3D12_RESOURCE_BARRIER toFinal = Transition(buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
    m_commandList->ResourceBarrier(1, &toFinal);

    THROW_IF_FAILED(m_commandList->Close());
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(_countof(lists), lists);
    WaitForGpu();
    return buffer;
}

void Renderer::CreateWindowSizeDependentResources()
{
    // ---- バックバッファの RTV（UNORM のバッファを sRGB ビューで扱う）----
    for (UINT i = 0; i < kFrameCount; ++i)
    {
        THROW_IF_FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i])));
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
        rtvDesc.Format        = kRenderTargetFormat;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        m_device->CreateRenderTargetView(m_backBuffers[i].Get(), &rtvDesc, RtvHandle(i));
    }

    const D3D12_HEAP_PROPERTIES defaultHeap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);

    // ---- MSAA レンダーターゲット（毎フレーム、ここに描いてからバックバッファへ解決する）----
    if (m_sampleCount > 1)
    {
        const D3D12_RESOURCE_DESC desc = Texture2DDesc(kRenderTargetFormat, m_width, m_height, m_sampleCount,
                                                       D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_CLEAR_VALUE clearValue = {};
        clearValue.Format = kRenderTargetFormat;
        std::memcpy(clearValue.Color, kClearColor, sizeof(kClearColor));
        THROW_IF_FAILED(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                          D3D12_RESOURCE_STATE_RESOLVE_SOURCE, &clearValue,
                                                          IID_PPV_ARGS(&m_msaaRenderTarget)));
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
        rtvDesc.Format        = kRenderTargetFormat;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
        m_device->CreateRenderTargetView(m_msaaRenderTarget.Get(), &rtvDesc, RtvHandle(kFrameCount));
    }

    // ---- 深度ステンシルバッファ ----
    const D3D12_RESOURCE_DESC depthDesc = Texture2DDesc(kDepthStencilFormat, m_width, m_height, m_sampleCount,
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
    D3D12_CLEAR_VALUE depthClear = {};
    depthClear.Format               = kDepthStencilFormat;
    depthClear.DepthStencil.Depth   = 1.0f;
    depthClear.DepthStencil.Stencil = 0;
    THROW_IF_FAILED(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &depthDesc,
                                                      D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear,
                                                      IID_PPV_ARGS(&m_depthStencil)));
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
    dsvDesc.Format        = kDepthStencilFormat;
    dsvDesc.ViewDimension = m_sampleCount > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
    m_device->CreateDepthStencilView(m_depthStencil.Get(), &dsvDesc, DsvHandle());
}

void Renderer::Resize(UINT width, UINT height)
{
    if (!m_swapChain)
    {
        return;
    }
    width  = std::max(1u, width);
    height = std::max(1u, height);
    if (width == m_width && height == m_height)
    {
        return;
    }

    // バックバッファを参照しているリソースをすべて解放してからサイズを変える
    WaitForGpu();
    for (ComPtr<ID3D12Resource>& backBuffer : m_backBuffers)
    {
        backBuffer.Reset();
    }
    m_msaaRenderTarget.Reset();
    m_depthStencil.Reset();

    THROW_IF_FAILED(m_swapChain->ResizeBuffers(kFrameCount, width, height, kSwapChainFormat, 0));
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
    m_width      = width;
    m_height     = height;
    CreateWindowSizeDependentResources();
}

// =============================================================================
// 描画
// =============================================================================

D3D12_GPU_VIRTUAL_ADDRESS Renderer::Upload(FrameResource& frame, const void* data, UINT size, UINT alignment)
{
    const UINT offset = AlignUp(frame.uploadOffset, alignment);
    if (offset + size > kUploadBufferSize)
    {
        throw std::runtime_error("アップロードバッファが不足しました。");
    }
    std::memcpy(frame.uploadCpu + offset, data, size);
    frame.uploadOffset = offset + size;
    return frame.uploadGpu + offset;
}

void Renderer::Render(const SceneParams& scene)
{
    FrameResource& frame = m_frames[m_frameIndex];

    // このフレームリソースを前回使った GPU 処理は MoveToNextFrame() で完了を待ってある
    THROW_IF_FAILED(frame.commandAllocator->Reset());
    THROW_IF_FAILED(m_commandList->Reset(frame.commandAllocator.Get(), nullptr));
    frame.uploadOffset = 0;

    // ------------------------------------------------------------------
    // 定数バッファを書き込む
    // HLSL では mul(v, M) を使うので、DirectXMath の行列を転置してから渡す。
    // ------------------------------------------------------------------
    const XMMATRIX view       = XMLoadFloat4x4(&scene.view);
    const XMMATRIX projection = XMLoadFloat4x4(&scene.projection);
    const XMVECTOR lightDir   = XMVector3Normalize(XMLoadFloat3(&scene.lightDirection));

    FrameConstants frameConstants = {};
    XMStoreFloat4x4(&frameConstants.viewProjection, XMMatrixTranspose(view * projection));
    frameConstants.cameraPosition = scene.cameraPosition;
    frameConstants.time           = scene.time;
    XMStoreFloat3(&frameConstants.lightDirection, lightDir);
    frameConstants.displayMode  = static_cast<uint32_t>(scene.displayMode);
    frameConstants.lightColor   = { 2.6f, 2.45f, 2.25f };
    frameConstants.selectedBone = scene.selectedBone;
    frameConstants.skyColor     = { 0.30f, 0.36f, 0.48f };
    frameConstants.groundColor  = { 0.10f, 0.09f, 0.08f };
    frameConstants.fogColor     = { kClearColor[0], kClearColor[1], kClearColor[2] };
    frameConstants.fogDensity   = 0.06f;
    const D3D12_GPU_VIRTUAL_ADDRESS frameCB = UploadConstants(frame, frameConstants);

    const XMMATRIX characterWorld = XMLoadFloat4x4(&scene.characterWorld);
    ObjectConstants characterConstants = {};
    XMStoreFloat4x4(&characterConstants.world, XMMatrixTranspose(characterWorld));
    characterConstants.color = { 1.0f, 1.0f, 1.0f, 1.0f };
    const D3D12_GPU_VIRTUAL_ADDRESS characterCB = UploadConstants(frame, characterConstants);

    // 平面投影シャドウ: キャラクターを光の向きに沿って地面 (y = 0) へ押しつぶす行列。
    // 地面とのちらつき（Z ファイティング）を避けるため、少しだけ上の平面に投影する。
    const XMVECTOR shadowPlane = XMVectorSet(0.0f, 1.0f, 0.0f, -0.002f);
    const XMVECTOR toLight     = XMVectorSetW(XMVectorNegate(lightDir), 0.0f); // w = 0 は平行光源
    ObjectConstants shadowConstants = {};
    XMStoreFloat4x4(&shadowConstants.world, XMMatrixTranspose(characterWorld * XMMatrixShadow(shadowPlane, toLight)));
    shadowConstants.color = { 0.0f, 0.0f, 0.0f, 0.45f };
    const D3D12_GPU_VIRTUAL_ADDRESS shadowCB = UploadConstants(frame, shadowConstants);

    ObjectConstants groundConstants = {};
    XMStoreFloat4x4(&groundConstants.world, XMMatrixIdentity());
    groundConstants.color = { 1.0f, 1.0f, 1.0f, 1.0f };
    const D3D12_GPU_VIRTUAL_ADDRESS groundCB = UploadConstants(frame, groundConstants);

    // ボーン行列パレット（スキニング行列）。使わない分は単位行列で埋める。
    BoneConstants boneConstants = {};
    const size_t  boneCount = scene.skinMatrices ? std::min<size_t>(scene.skinMatrices->size(), kMaxBones) : 0;
    for (size_t i = 0; i < kMaxBones; ++i)
    {
        const XMMATRIX skin = i < boneCount ? XMLoadFloat4x4(&(*scene.skinMatrices)[i]) : XMMatrixIdentity();
        XMStoreFloat4x4(&boneConstants.bones[i], XMMatrixTranspose(skin));
    }
    const D3D12_GPU_VIRTUAL_ADDRESS boneCB = UploadConstants(frame, boneConstants);

    // スケルトン表示用の線分（毎フレーム変わるのでアップロードバッファから直接読む）
    D3D12_VERTEX_BUFFER_VIEW lineVbv         = {};
    UINT                     lineVertexCount = 0;
    if (scene.lines && !scene.lines->empty())
    {
        lineVertexCount = static_cast<UINT>(std::min<size_t>(scene.lines->size(), kMaxLineVertices)) & ~1u;
        const UINT bytes = lineVertexCount * static_cast<UINT>(sizeof(LineVertex));
        lineVbv.BufferLocation = Upload(frame, scene.lines->data(), bytes, 16);
        lineVbv.SizeInBytes    = bytes;
        lineVbv.StrideInBytes  = sizeof(LineVertex);
    }

    // ------------------------------------------------------------------
    // コマンドを記録する
    // ------------------------------------------------------------------
    const bool                        msaa         = m_sampleCount > 1;
    ID3D12Resource*                   backBuffer   = m_backBuffers[m_frameIndex].Get();
    ID3D12Resource*                   renderTarget = msaa ? m_msaaRenderTarget.Get() : backBuffer;
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv          = msaa ? RtvHandle(kFrameCount) : RtvHandle(m_frameIndex);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv          = DsvHandle();

    const D3D12_RESOURCE_BARRIER toRenderTarget = Transition(
        renderTarget, msaa ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    m_commandList->ResourceBarrier(1, &toRenderTarget);

    m_commandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    m_commandList->ClearRenderTargetView(rtv, kClearColor, 0, nullptr);
    m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, nullptr);

    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f };
    const D3D12_RECT     scissor  = { 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
    m_commandList->RSSetViewports(1, &viewport);
    m_commandList->RSSetScissorRects(1, &scissor);

    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    m_commandList->SetGraphicsRootConstantBufferView(0, frameCB);
    m_commandList->SetGraphicsRootConstantBufferView(2, boneCB);
    m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // 1) 地面
    m_commandList->SetPipelineState(m_psoGround.Get());
    m_commandList->SetGraphicsRootConstantBufferView(1, groundCB);
    m_commandList->IASetVertexBuffers(0, 1, &m_groundVbv);
    m_commandList->IASetIndexBuffer(&m_groundIbv);
    m_commandList->DrawIndexedInstanced(6, 1, 0, 0, 0);

    if (m_characterIndexCount > 0)
    {
        m_commandList->IASetVertexBuffers(0, 1, &m_characterVbv);
        m_commandList->IASetIndexBuffer(&m_characterIbv);

        // 2) 影（同じスキンメッシュを影行列付きで描く）
        if (scene.showShadow)
        {
            m_commandList->SetPipelineState(m_psoShadow.Get());
            m_commandList->OMSetStencilRef(0);
            m_commandList->SetGraphicsRootConstantBufferView(1, shadowCB);
            m_commandList->DrawIndexedInstanced(m_characterIndexCount, 1, 0, 0, 0);
        }

        // 3) キャラクター本体。スキニング（頂点の変形）は頂点シェーダーで行われる。
        m_commandList->SetPipelineState(scene.wireframe ? m_psoSkinnedWireframe.Get() : m_psoSkinned.Get());
        m_commandList->SetGraphicsRootConstantBufferView(1, characterCB);
        m_commandList->DrawIndexedInstanced(m_characterIndexCount, 1, 0, 0, 0);
    }

    // 4) スケルトン
    if (lineVertexCount > 0)
    {
        m_commandList->SetPipelineState(m_psoLine.Get());
        m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        m_commandList->IASetVertexBuffers(0, 1, &lineVbv);
        m_commandList->DrawInstanced(lineVertexCount, 1, 0, 0);
    }

    // ------------------------------------------------------------------
    // MSAA を解決してバックバッファへ → (スクリーンショット) → Present
    // ------------------------------------------------------------------
    D3D12_RESOURCE_STATES backBufferState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    if (msaa)
    {
        const D3D12_RESOURCE_BARRIER barriers[] = {
            Transition(m_msaaRenderTarget.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
            Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RESOLVE_DEST),
        };
        m_commandList->ResourceBarrier(_countof(barriers), barriers);
        m_commandList->ResolveSubresource(backBuffer, 0, m_msaaRenderTarget.Get(), 0, kRenderTargetFormat);
        backBufferState = D3D12_RESOURCE_STATE_RESOLVE_DEST;
    }

    const bool capture = m_screenshotPending;
    if (capture)
    {
        const D3D12_RESOURCE_BARRIER toCopySource = Transition(backBuffer, backBufferState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        m_commandList->ResourceBarrier(1, &toCopySource);
        backBufferState = D3D12_RESOURCE_STATE_COPY_SOURCE;
        RecordScreenshotCopy(backBuffer);
    }

    const D3D12_RESOURCE_BARRIER toPresent = Transition(backBuffer, backBufferState, D3D12_RESOURCE_STATE_PRESENT);
    m_commandList->ResourceBarrier(1, &toPresent);

    THROW_IF_FAILED(m_commandList->Close());
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(_countof(lists), lists);

    // 垂直同期を待って表示
    const HRESULT presentResult = m_swapChain->Present(1, 0);
    if (presentResult == DXGI_ERROR_DEVICE_REMOVED || presentResult == DXGI_ERROR_DEVICE_RESET)
    {
        const HRESULT reason = presentResult == DXGI_ERROR_DEVICE_REMOVED ? m_device->GetDeviceRemovedReason() : presentResult;
        char message[128];
        sprintf_s(message, "GPU デバイスが失われました (HRESULT = 0x%08X)", static_cast<unsigned int>(reason));
        throw std::runtime_error(message);
    }
    THROW_IF_FAILED(presentResult);

    if (capture)
    {
        WaitForGpu();
        SaveScreenshot();
        m_screenshotPending = false;
    }

    MoveToNextFrame();
}

void Renderer::MoveToNextFrame()
{
    // 今のフレームの GPU 処理が終わったら進むフェンス値を積んでおく
    FrameResource& current = m_frames[m_frameIndex];
    current.fenceValue     = m_nextFenceValue++;
    THROW_IF_FAILED(m_commandQueue->Signal(m_fence.Get(), current.fenceValue));

    // 次に使うフレームリソースを、GPU がまだ使っていれば終わるまで待つ
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
    WaitForFenceValue(m_frames[m_frameIndex].fenceValue);
}

void Renderer::WaitForFenceValue(UINT64 value) noexcept
{
    if (m_fence && m_fence->GetCompletedValue() < value)
    {
        if (SUCCEEDED(m_fence->SetEventOnCompletion(value, m_fenceEvent)))
        {
            WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
        }
    }
}

void Renderer::WaitForGpu() noexcept
{
    if (!m_commandQueue || !m_fence || !m_fenceEvent)
    {
        return;
    }
    const UINT64 value = m_nextFenceValue++;
    if (SUCCEEDED(m_commandQueue->Signal(m_fence.Get(), value)))
    {
        WaitForFenceValue(value);
    }
}

D3D12_CPU_DESCRIPTOR_HANDLE Renderer::RtvHandle(UINT index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(index) * m_rtvDescriptorSize;
    return handle;
}

D3D12_CPU_DESCRIPTOR_HANDLE Renderer::DsvHandle() const
{
    return m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
}

// =============================================================================
// スクリーンショット
// =============================================================================

void Renderer::RequestScreenshot(const std::wstring& path)
{
    m_screenshotPath    = path;
    m_screenshotPending = true;
}

bool Renderer::PopScreenshotResult(bool& succeeded, std::wstring& message)
{
    if (!m_hasScreenshotResult)
    {
        return false;
    }
    succeeded             = m_screenshotSucceeded;
    message               = m_screenshotMessage;
    m_hasScreenshotResult = false;
    return true;
}

void Renderer::RecordScreenshotCopy(ID3D12Resource* backBuffer)
{
    // バックバッファを CPU から読めるリードバックバッファへコピーする
    const D3D12_RESOURCE_DESC desc       = backBuffer->GetDesc();
    UINT64                    totalBytes = 0;
    m_device->GetCopyableFootprints(&desc, 0, 1, 0, &m_readbackFootprint, nullptr, nullptr, &totalBytes);
    m_readbackBytes = totalBytes;

    if (!m_readbackBuffer || m_readbackBuffer->GetDesc().Width < totalBytes)
    {
        m_readbackBuffer.Reset();
        const D3D12_HEAP_PROPERTIES readbackHeap = HeapProperties(D3D12_HEAP_TYPE_READBACK);
        const D3D12_RESOURCE_DESC   bufferDesc   = BufferDesc(totalBytes);
        THROW_IF_FAILED(m_device->CreateCommittedResource(&readbackHeap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                          D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                          IID_PPV_ARGS(&m_readbackBuffer)));
    }

    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource       = m_readbackBuffer.Get();
    destination.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = m_readbackFootprint;

    D3D12_TEXTURE_COPY_LOCATION source = {};
    source.pResource        = backBuffer;
    source.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;

    m_commandList->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
}

void Renderer::SaveScreenshot()
{
    const UINT   width    = m_readbackFootprint.Footprint.Width;
    const UINT   height   = m_readbackFootprint.Footprint.Height;
    const UINT   rowPitch = m_readbackFootprint.Footprint.RowPitch;
    const size_t offset   = static_cast<size_t>(m_readbackFootprint.Offset);

    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 3);
    uint8_t*             mapped = nullptr;
    // 各行は RowPitch (256 バイト境界) ごとに並ぶが、最終行は「幅 × 4 バイト」で終わる。
    // そのため読み取り範囲は RowPitch × 高さ ではなく、GetCopyableFootprints が返した合計サイズにする
    // （幅 × 4 が 256 の倍数でないとき、RowPitch × 高さ はバッファの外まではみ出す）。
    const D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(m_readbackBytes) };
    THROW_IF_FAILED(m_readbackBuffer->Map(0, &readRange, reinterpret_cast<void**>(&mapped)));
    for (UINT y = 0; y < height; ++y)
    {
        const uint8_t* source      = mapped + offset + static_cast<size_t>(y) * rowPitch;
        uint8_t*       destination = pixels.data() + static_cast<size_t>(y) * width * 3;
        for (UINT x = 0; x < width; ++x)
        {
            // RGBA → BGR
            destination[x * 3 + 0] = source[x * 4 + 2];
            destination[x * 3 + 1] = source[x * 4 + 1];
            destination[x * 3 + 2] = source[x * 4 + 0];
        }
    }
    const D3D12_RANGE noWrite = { 0, 0 };
    m_readbackBuffer->Unmap(0, &noWrite);

    std::wstring error;
    m_screenshotSucceeded = SavePngBgr24(m_screenshotPath, width, height, pixels, error);
    m_screenshotMessage   = m_screenshotSucceeded ? m_screenshotPath : error;
    m_hasScreenshotResult = true;
}

// =============================================================================
// デバッグ
// =============================================================================

std::vector<std::string> Renderer::DrainDebugMessages()
{
    std::vector<std::string> messages;
#if defined(_DEBUG)
    if (m_infoQueue)
    {
        const UINT64 count = m_infoQueue->GetNumStoredMessages();
        for (UINT64 i = 0; i < count; ++i)
        {
            SIZE_T length = 0;
            if (FAILED(m_infoQueue->GetMessage(i, nullptr, &length)) || length == 0)
            {
                continue;
            }
            std::vector<uint8_t> storage(length);
            D3D12_MESSAGE*       message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if (FAILED(m_infoQueue->GetMessage(i, message, &length)))
            {
                continue;
            }
            const char* severity = nullptr;
            switch (message->Severity)
            {
            case D3D12_MESSAGE_SEVERITY_CORRUPTION: severity = "CORRUPTION"; break;
            case D3D12_MESSAGE_SEVERITY_ERROR:      severity = "ERROR";      break;
            case D3D12_MESSAGE_SEVERITY_WARNING:    severity = "WARNING";    break;
            default:                                break; // INFO / MESSAGE は捨てる
            }
            if (severity)
            {
                messages.push_back(std::string("[D3D12 ") + severity + "] " + message->pDescription);
            }
        }
        m_infoQueue->ClearStoredMessages();
    }
#endif
    return messages;
}
