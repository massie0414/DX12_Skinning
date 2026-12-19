// =============================================================================
// DX12 Skinning - エントリーポイント（ウィンドウ作成とメッセージループ）
// =============================================================================

#include "App.h"

#include <shellapi.h>
#include <windowsx.h>

#include <exception>

namespace
{
    constexpr wchar_t kWindowClassName[] = L"DX12SkinningWindow";

    App*               g_app = nullptr;
    std::exception_ptr g_pendingException; // ウィンドウプロシージャ内で発生した例外

    // ウィンドウプロシージャから例外を外へ投げないように捕まえ、メッセージループを抜ける。
    template <typename Function>
    void Guard(Function&& function)
    {
        try
        {
            function();
        }
        catch (...)
        {
            if (!g_pendingException)
            {
                g_pendingException = std::current_exception();
            }
            PostQuitMessage(1);
        }
    }

    LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_SIZE:
            if (g_app && wParam != SIZE_MINIMIZED)
            {
                Guard([&] { g_app->OnResize(LOWORD(lParam), HIWORD(lParam)); });
            }
            return 0;

        case WM_DPICHANGED:
        {
            // 別の DPI のモニターへ移動したら、推奨されたサイズに合わせる
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = { 320, 240 };
            return 0;

        case WM_KEYDOWN:
            if (g_app)
            {
                Guard([&] { g_app->OnKeyDown(wParam, (GetKeyState(VK_SHIFT) & 0x8000) != 0); });
            }
            return 0;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            SetCapture(hwnd);
            if (g_app)
            {
                g_app->OnMouseDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            }
            return 0;

        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
            if ((wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) == 0)
            {
                ReleaseCapture();
            }
            return 0;

        case WM_MOUSEMOVE:
            if (g_app)
            {
                g_app->OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), wParam);
            }
            return 0;

        case WM_MOUSEWHEEL:
            if (g_app)
            {
                g_app->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            }
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    float ParseFloat(const wchar_t* text)
    {
        return static_cast<float>(_wtof(text));
    }

    // コマンドライン引数（主にスクリーンショットの自動撮影用。README 参照）
    AppOptions ParseCommandLine()
    {
        AppOptions options;
        int        argc = 0;
        LPWSTR*    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (!argv)
        {
            return options;
        }

        const auto next = [&](int& i) -> const wchar_t* { return (i + 1 < argc) ? argv[++i] : L""; };
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring arg = argv[i];
            if (arg == L"--warp")           { options.useWarp = true; }
            else if (arg == L"--width")     { options.width = static_cast<UINT>(std::max(64, _wtoi(next(i)))); }
            else if (arg == L"--height")    { options.height = static_cast<UINT>(std::max(64, _wtoi(next(i)))); }
            else if (arg == L"--clip")      { options.clip = _wtoi(next(i)); }
            else if (arg == L"--time")      { options.fixedTime = ParseFloat(next(i)); }
            else if (arg == L"--mode")      { options.displayMode = _wtoi(next(i)); }
            else if (arg == L"--bone")      { options.selectedBone = next(i); }
            else if (arg == L"--skeleton")  { options.showSkeleton = true; }
            else if (arg == L"--wireframe") { options.wireframe = true; }
            else if (arg == L"--no-shadow") { options.showShadow = false; }
            else if (arg == L"--yaw")       { options.cameraYaw = ParseFloat(next(i)); }
            else if (arg == L"--pitch")     { options.cameraPitch = ParseFloat(next(i)); }
            else if (arg == L"--distance")  { options.cameraDistance = ParseFloat(next(i)); }
            else if (arg == L"--capture")   { options.capturePath = next(i); }
            else if (arg == L"--frames")    { options.captureFrames = _wtoi(next(i)); }
            else if (arg == L"--log")       { options.logPath = next(i); }
        }
        LocalFree(argv);
        return options;
    }

    void ReportError(const AppOptions& options, const std::wstring& message)
    {
        OutputDebugStringW((L"[DX12 Skinning] " + message + L"\n").c_str());
        if (!options.logPath.empty())
        {
            FILE* file = nullptr;
            if (_wfopen_s(&file, options.logPath.c_str(), L"ab") == 0 && file)
            {
                fprintf(file, "[ERROR] %s\n", WideToUtf8(message).c_str());
                fclose(file);
            }
        }
        // 自動撮影モードではダイアログで止まらないようにする
        if (options.capturePath.empty())
        {
            MessageBoxW(nullptr, message.c_str(), L"DX12 Skinning - エラー", MB_OK | MB_ICONERROR);
        }
    }

    int Run(HINSTANCE instance, int showCommand, const AppOptions& options)
    {
        WNDCLASSEXW windowClass   = {};
        windowClass.cbSize        = sizeof(windowClass);
        windowClass.style         = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc   = WindowProc;
        windowClass.hInstance     = instance;
        windowClass.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kWindowClassName;
        if (!RegisterClassExW(&windowClass))
        {
            THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
        }

        // クライアント領域が指定サイズになるようにウィンドウの大きさを決める。
        // 通常起動ではシステムの DPI に合わせて拡大し、撮影モードでは指定ピクセルちょうどにする。
        const UINT  dpi   = options.capturePath.empty() ? GetDpiForSystem() : USER_DEFAULT_SCREEN_DPI;
        const DWORD style = WS_OVERLAPPEDWINDOW;
        RECT rect = { 0, 0, MulDiv(static_cast<int>(options.width), static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI),
                      MulDiv(static_cast<int>(options.height), static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI) };
        AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);

        HWND hwnd = CreateWindowExW(0, kWindowClassName, L"DX12 Skinning", style, CW_USEDEFAULT, CW_USEDEFAULT,
                                    rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
        if (!hwnd)
        {
            THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
        }

        App app(options);
        struct AppPointerScope // 例外で抜けても g_app を確実に無効化する
        {
            ~AppPointerScope() { g_app = nullptr; }
        } appPointerScope;

        app.Initialize(hwnd);
        g_app = &app;
        ShowWindow(hwnd, options.capturePath.empty() ? showCommand : SW_SHOWNOACTIVATE);

        // メッセージがなければ描画し続けるゲームループ
        MSG  message = {};
        bool running = true;
        while (running)
        {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                {
                    running = false;
                    break;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (!running || g_pendingException)
            {
                break;
            }
            if (app.ShouldQuit())
            {
                DestroyWindow(hwnd); // WM_DESTROY → WM_QUIT でループを抜ける
                continue;
            }
            if (IsIconic(hwnd))
            {
                WaitMessage(); // 最小化中は描画しない
                continue;
            }
            Guard([&] { app.Tick(); });
        }

        g_app = nullptr;
        if (IsWindow(hwnd))
        {
            DestroyWindow(hwnd);
        }
        // 残っているメッセージ（WM_QUIT を含む）を捨てる。
        // WM_QUIT が残ったままだと、この後に出すエラーダイアログがすぐに閉じてしまう。
        MSG leftover = {};
        while (PeekMessageW(&leftover, nullptr, 0, 0, PM_REMOVE))
        {
        }
        if (g_pendingException)
        {
            app.FlushDebugMessages(); // 原因の手がかりになるデバッグレイヤーのメッセージをログに残す
            std::rethrow_exception(g_pendingException);
        }
        return app.ExitCode();
    }
} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int showCommand)
{
    // 高 DPI 環境でぼやけないように、モニターごとの DPI を認識する
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // スクリーンショット保存 (WIC) のために COM を初期化する
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    const AppOptions options  = ParseCommandLine();
    int              exitCode = 0;
    try
    {
        exitCode = Run(instance, showCommand, options);
    }
    catch (const std::exception& e)
    {
        ReportError(options, Utf8ToWide(e.what()));
        exitCode = 1;
    }

    if (SUCCEEDED(comResult))
    {
        CoUninitialize();
    }
    return exitCode;
}
