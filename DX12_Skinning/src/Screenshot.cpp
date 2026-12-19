#include "Screenshot.h"

#include <wincodec.h>

namespace
{
    std::wstring FormatError(const wchar_t* step, HRESULT hr)
    {
        wchar_t buffer[256];
        swprintf_s(buffer, L"%s に失敗しました (HRESULT = 0x%08X)", step, static_cast<unsigned int>(hr));
        return buffer;
    }
}

bool SavePngBgr24(const std::wstring& path, UINT width, UINT height, const std::vector<uint8_t>& pixels,
                  std::wstring& errorMessage)
{
    const UINT stride = width * 3;
    if (pixels.size() < static_cast<size_t>(stride) * height)
    {
        errorMessage = L"画像データのサイズが足りません";
        return false;
    }

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) { errorMessage = FormatError(L"WIC ファクトリの作成", hr); return false; }

    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) { hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE); }
    if (FAILED(hr)) { errorMessage = FormatError(L"ファイルを開く処理", hr); return false; }

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) { hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache); }
    if (FAILED(hr)) { errorMessage = FormatError(L"PNG エンコーダーの初期化", hr); return false; }

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2>         properties;
    hr = encoder->CreateNewFrame(&frame, &properties);
    if (SUCCEEDED(hr)) { hr = frame->Initialize(properties.Get()); }
    if (SUCCEEDED(hr)) { hr = frame->SetSize(width, height); }
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) { hr = frame->SetPixelFormat(&format); }
    if (SUCCEEDED(hr) && format != GUID_WICPixelFormat24bppBGR) { hr = E_FAIL; }
    if (FAILED(hr)) { errorMessage = FormatError(L"PNG フレームの設定", hr); return false; }

    hr = frame->WritePixels(height, stride, static_cast<UINT>(pixels.size()), const_cast<BYTE*>(pixels.data()));
    if (SUCCEEDED(hr)) { hr = frame->Commit(); }
    if (SUCCEEDED(hr)) { hr = encoder->Commit(); }
    if (FAILED(hr)) { errorMessage = FormatError(L"PNG の書き込み", hr); return false; }

    return true;
}
