#pragma once

// =============================================================================
// 共通ヘッダー: Windows / Direct3D 12 / DirectXMath と小さなユーティリティ
// =============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <wrl/client.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <DirectXMath.h>

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

// HRESULT が失敗していたら、失敗した式とソース位置を含む例外を投げる。
inline void ThrowIfFailedImpl(HRESULT hr, const char* expression, const char* file, int line)
{
    if (FAILED(hr))
    {
        char message[1024];
        sprintf_s(message, "%s\nHRESULT = 0x%08X\n%s(%d)",
                  expression, static_cast<unsigned int>(hr), file, line);
        throw std::runtime_error(message);
    }
}

#define THROW_IF_FAILED(expr) ThrowIfFailedImpl((expr), #expr, __FILE__, __LINE__)

// UTF-8 文字列を UTF-16 (wchar_t) に変換する。
inline std::wstring Utf8ToWide(const std::string& text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

// UTF-16 文字列を UTF-8 に変換する。
inline std::string WideToUtf8(const std::wstring& text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}
