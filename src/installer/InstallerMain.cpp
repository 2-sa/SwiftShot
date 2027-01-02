#include "installer/InstallEngine.hpp"
#include "installer/Resource.h"

#include <Windows.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;
using swiftshot::installer::InstallEngine;
using swiftshot::installer::InstallResult;

namespace {

constexpr wchar_t kClassName[] = L"SwiftShotSetupSplash";
constexpr UINT kMsgProgress = WM_APP + 1;
constexpr UINT kMsgDone = WM_APP + 2;

struct ProgressPayload {
    int percent;
    std::wstring status;
};

struct SplashAlive {
    std::mutex mtx;
    HWND hwnd = nullptr;
    bool alive = true;
};

struct SplashState {
    HWND hwnd = nullptr;
    int width = 320;
    int height = 320;
    float dpiScale = 1.0f;
    bool uninstallMode = false;
    int percent = 5;
    std::wstring status = L"جارٍ التجهيز...";
    bool finished = false;
    bool failed = false;
    std::wstring errorText;
    std::wstring errorDetail;
    std::shared_ptr<SplashAlive> alive = std::make_shared<SplashAlive>();

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1Bitmap> iconBmp;
    ComPtr<IDWriteTextFormat> titleFmt;
    ComPtr<IDWriteTextFormat> statusFmt;
    ComPtr<IDWriteTextFormat> errFmt;
};

SplashState* g_state = nullptr;

D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a);
}

ComPtr<ID2D1Bitmap> LoadInstallerIconBitmap(ID2D1RenderTarget* rt) {
    if (!rt) return nullptr;
    HICON hIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDI_INSTALLER),
        IMAGE_ICON, 128, 128, LR_DEFAULTCOLOR));
    if (!hIcon) return nullptr;

    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> wicBmp;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<ID2D1Bitmap> d2dBmp;

    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateBitmapFromHICON(hIcon, &wicBmp)) &&
        SUCCEEDED(wic->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(
            wicBmp.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr, 0.0,
            WICBitmapPaletteTypeCustom))) {
        rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dBmp);
    }

    DestroyIcon(hIcon);
    return d2dBmp;
}

void EnsureRt(SplashState& s) {
    if (s.rt || !s.hwnd || !s.d2d) return;
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const UINT32 pxW = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
    const UINT32 pxH = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
    s.d2d->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f),
        D2D1::HwndRenderTargetProperties(s.hwnd, D2D1::SizeU(pxW, pxH)),
        &s.rt);
    if (s.rt) {
        s.rt->CreateSolidColorBrush(Hex(0xFFFFFF), &s.brush);
        s.iconBmp = LoadInstallerIconBitmap(s.rt.Get());
    }
}

void RenderSplash(SplashState& s) {
    EnsureRt(s);
    if (!s.rt || !s.brush) return;

    s.rt->BeginDraw();
    s.rt->SetTransform(D2D1::Matrix3x2F::Scale(s.dpiScale, s.dpiScale));
    s.rt->Clear(Hex(0x1E1F22));

    auto fillRound = [&](float x, float y, float w, float h, float r, D2D1_COLOR_F c) {
        s.brush->SetColor(c);
        s.rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), s.brush.Get());
    };
    auto strokeRound = [&](float x, float y, float w, float h, float r, D2D1_COLOR_F c, float wdt = 1.0f) {
        s.brush->SetColor(c);
        s.rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), s.brush.Get(), wdt);
    };

    strokeRound(0.5f, 0.5f, static_cast<float>(s.width) - 1.0f, static_cast<float>(s.height) - 1.0f, 12.0f, Hex(0x313338), 1.0f);

    if (!s.uninstallMode && s.iconBmp) {
        s.rt->DrawBitmap(
            s.iconBmp.Get(),
            D2D1::RectF(126.0f, 44.0f, 194.0f, 112.0f),
            1.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    const float titleY = s.uninstallMode ? 36.0f : 126.0f;
    s.brush->SetColor(Hex(0xF2F3F5));
    if (s.titleFmt) {
        constexpr wchar_t kTitle[] = L"SwiftShot";
        s.rt->DrawTextW(kTitle, static_cast<UINT32>(wcslen(kTitle)), s.titleFmt.Get(), D2D1::RectF(20, titleY, static_cast<float>(s.width) - 20, titleY + 30), s.brush.Get());
    }

    const float statusY = titleY + 34.0f;
    s.brush->SetColor(Hex(0x949BA4));
    if (s.statusFmt) {
        s.rt->DrawTextW(s.status.c_str(), static_cast<UINT32>(s.status.size()), s.statusFmt.Get(),
            D2D1::RectF(20, statusY, static_cast<float>(s.width) - 20, statusY + 24), s.brush.Get());
    }

    // Progress bar.
    const float barY = statusY + 38.0f;
    const float barW = static_cast<float>(s.width) - 80.0f;
    fillRound(40.0f, barY, barW, 5.0f, 2.5f, Hex(0x313338));
    const float fillW = std::max(8.0f, barW * (static_cast<float>(std::clamp(s.percent, 0, 100)) / 100.0f));
    fillRound(40.0f, barY, fillW, 5.0f, 2.5f, s.failed ? Hex(0xDA373C) : Hex(0x5865F2));

    if (s.failed) {
        s.brush->SetColor(Hex(0xF23F43));
        if (s.errFmt) {
            s.rt->DrawTextW(s.errorText.c_str(), static_cast<UINT32>(s.errorText.size()), s.errFmt.Get(),
                D2D1::RectF(20, barY + 14, static_cast<float>(s.width) - 20, barY + 34), s.brush.Get());
            s.brush->SetColor(Hex(0x949BA4));
            s.rt->DrawTextW(s.errorDetail.c_str(), static_cast<UINT32>(s.errorDetail.size()), s.errFmt.Get(),
                D2D1::RectF(20, barY + 34, static_cast<float>(s.width) - 20, barY + 62), s.brush.Get());
        }

        const float btnY = static_cast<float>(s.height) - 46.0f;
        fillRound(110.0f, btnY, 100.0f, 30.0f, 8.0f, Hex(0x2B2D31));
        strokeRound(110.0f, btnY, 100.0f, 30.0f, 8.0f, Hex(0x313338));
        s.brush->SetColor(Hex(0xF2F3F5));
        if (s.statusFmt) {
            s.rt->DrawTextW(L"إغلاق", 5, s.statusFmt.Get(), D2D1::RectF(110, btnY, 210, btnY + 30), s.brush.Get());
        }
    }

    if (s.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        s.iconBmp.Reset();
        s.brush.Reset();
        s.rt.Reset();
    }
}

LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            if (g_state) RenderSplash(*g_state);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN: {
            const float scale = (g_state && g_state->dpiScale > 0.0f) ? g_state->dpiScale : 1.0f;
            const int x = static_cast<int>(GET_X_LPARAM(lParam) / scale);
            const int y = static_cast<int>(GET_Y_LPARAM(lParam) / scale);
            if (g_state && g_state->failed && x >= 110 && x <= 210 && y >= g_state->height - 46 && y <= g_state->height - 16) {
                PostQuitMessage(1);
                return 0;
            }
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        case kMsgProgress: {
            auto* p = reinterpret_cast<ProgressPayload*>(lParam);
            if (p && g_state) {
                g_state->percent = p->percent;
                g_state->status = std::move(p->status);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete p;
            return 0;
        }
        case kMsgDone: {
            auto* r = reinterpret_cast<InstallResult*>(lParam);
            if (r && g_state) {
                if (r->success) {
                    if (!g_state->uninstallMode) {
                        InstallEngine::LaunchInstalledApp(r->installedExePath);
                    }
                    g_state->finished = true;
                    g_state->percent = 100;
                    g_state->status = g_state->uninstallMode ? L"أُزيل SwiftShot بنجاح." : L"اكتمل التثبيت!";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    SetTimer(hwnd, 1, 600, nullptr);
                } else {
                    g_state->finished = true;
                    g_state->failed = true;
                    g_state->status = g_state->uninstallMode ? L"تعذّرت الإزالة" : L"تعذّر التثبيت";
                    g_state->errorText = L"خطأ في خطوة: " + r->stepLabel;
                    g_state->errorDetail = r->errorDetail;
                    if (g_state->uninstallMode && g_state->height < 250) {
                        g_state->height = 250;
                        const int physW = static_cast<int>(g_state->width * g_state->dpiScale);
                        const int physH = static_cast<int>(g_state->height * g_state->dpiScale);
                        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, physW, physH, SWP_NOMOVE | SWP_NOACTIVATE);
                        g_state->iconBmp.Reset();
                        g_state->brush.Reset();
                        g_state->rt.Reset();
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            delete r;
            return 0;
        }
        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wParam);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (g_state && newDpi > 0) {
                g_state->dpiScale = static_cast<float>(newDpi) / 96.0f;
                if (suggested) {
                    SetWindowPos(
                        hwnd, HWND_TOPMOST,
                        suggested->left, suggested->top,
                        suggested->right - suggested->left,
                        suggested->bottom - suggested->top,
                        SWP_NOACTIVATE);
                }
                g_state->iconBmp.Reset();
                g_state->brush.Reset();
                g_state->rt.Reset();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_CLOSE:
            if (g_state && !g_state->finished && !g_state->failed) {
                return 0; // Prevent Alt+F4 mid-install from leaving a partial copy.
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_TIMER:
            KillTimer(hwnd, 1);
            PostQuitMessage(0);
            return 0;
        case WM_DESTROY:
            if (g_state && g_state->alive) {
                std::lock_guard<std::mutex> lock(g_state->alive->mtx);
                g_state->alive->alive = false;
                g_state->alive->hwnd = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    HANDLE setupMutex = CreateMutexW(nullptr, TRUE, L"Local\\SwiftShot_Setup_Mutex");
    if (!setupMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (setupMutex) CloseHandle(setupMutex);
        return 0;
    }
    struct MutexGuard {
        HANDLE h;
        ~MutexGuard() {
            if (h) {
                ReleaseMutex(h);
                CloseHandle(h);
            }
        }
    } mutexGuard{setupMutex};

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // Headless silent self-update mode (no splash window, zero interruption).
    if (lpCmdLine && wcsstr(lpCmdLine, L"--silent") != nullptr && wcsstr(lpCmdLine, L"--uninstall") == nullptr) {
        InstallResult res = InstallEngine::Install({});
        if (res.success) {
            InstallEngine::LaunchInstalledApp(res.installedExePath);
        }
        if (SUCCEEDED(coHr)) CoUninitialize();
        return res.success ? 0 : 1;
    }

    SplashState state;
    g_state = &state;
    if (lpCmdLine && wcsstr(lpCmdLine, L"--uninstall") != nullptr) {
        state.uninstallMode = true;
        state.height = 200;
        state.status = L"جارٍ إزالة SwiftShot...";
    } else {
        state.status = L"جارٍ تثبيت SwiftShot...";
    }

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, state.d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(state.dwrite.GetAddressOf()));
    if (state.dwrite) {
        state.dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 20.0f, L"en-us", &state.titleFmt);
        state.dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"ar-SA", &state.statusFmt);
        state.dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"ar-SA", &state.errFmt);
        if (state.titleFmt) {
            state.titleFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            state.titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (state.statusFmt) {
            state.statusFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            state.statusFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            state.statusFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (state.errFmt) {
            state.errFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            state.errFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            state.errFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SplashWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_INSTALLER));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    static HBRUSH s_bgBrush = CreateSolidBrush(RGB(0x1E, 0x1F, 0x22));
    wc.hbrBackground = s_bgBrush;
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    const UINT sysDpi = GetDpiForSystem();
    state.dpiScale = (sysDpi > 0) ? (static_cast<float>(sysDpi) / 96.0f) : 1.0f;
    const int physW = static_cast<int>(state.width * state.dpiScale);
    const int physH = static_cast<int>(state.height * state.dpiScale);
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR hMon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);
    const int sx = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - physW) / 2;
    const int sy = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - physH) / 2;
    state.hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_APPWINDOW,
        kClassName,
        L"SwiftShot Setup",
        WS_POPUP,
        sx, sy, physW, physH,
        nullptr, nullptr, hInstance, nullptr);
    if (!state.hwnd) {
        if (SUCCEEDED(coHr)) CoUninitialize();
        return 1;
    }

    // Match the target monitor's DPI before first paint (PerMonitorV2).
    const UINT winDpi = GetDpiForWindow(state.hwnd);
    if (winDpi > 0 && winDpi != sysDpi) {
        state.dpiScale = static_cast<float>(winDpi) / 96.0f;
        const int scaledW = static_cast<int>(state.width * state.dpiScale);
        const int scaledH = static_cast<int>(state.height * state.dpiScale);
        const int nsx = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - scaledW) / 2;
        const int nsy = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - scaledH) / 2;
        SetWindowPos(state.hwnd, HWND_TOPMOST, nsx, nsy, scaledW, scaledH, SWP_NOACTIVATE);
    }

    {
        std::lock_guard<std::mutex> lock(state.alive->mtx);
        state.alive->hwnd = state.hwnd;
        state.alive->alive = true;
    }

    const DWORD darkMode = 1; // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(state.hwnd, 20, &darkMode, sizeof(darkMode));
    const DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(state.hwnd, 33, &cornerPref, sizeof(cornerPref));
    ShowWindow(state.hwnd, SW_SHOW);
    UpdateWindow(state.hwnd);

    std::shared_ptr<SplashAlive> alive = state.alive;
    const bool uninstall = state.uninstallMode;
    std::thread([alive, uninstall]() {
        auto progress = [alive](int pct, const std::wstring& status) {
            auto* payload = new ProgressPayload{pct, status};
            std::lock_guard<std::mutex> lock(alive->mtx);
            if (!alive->alive || !alive->hwnd || !IsWindow(alive->hwnd)
                || !PostMessageW(alive->hwnd, kMsgProgress, 0, reinterpret_cast<LPARAM>(payload))) {
                delete payload;
            }
        };
        InstallResult res = uninstall
            ? InstallEngine::Uninstall(progress, /*deferSelfCleanup=*/true)
            : InstallEngine::Install(progress);
        auto* heapRes = new InstallResult(std::move(res));
        std::lock_guard<std::mutex> lock(alive->mtx);
        if (!alive->alive || !alive->hwnd || !IsWindow(alive->hwnd)
            || !PostMessageW(alive->hwnd, kMsgDone, 0, reinterpret_cast<LPARAM>(heapRes))) {
            delete heapRes;
        }
    }).detach();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    const bool scheduleSelfCleanup = state.uninstallMode && state.finished && !state.failed;

    state.iconBmp.Reset();
    state.brush.Reset();
    state.rt.Reset();
    state.titleFmt.Reset();
    state.statusFmt.Reset();
    state.errFmt.Reset();
    state.dwrite.Reset();
    state.d2d.Reset();
    g_state = nullptr;
    if (SUCCEEDED(coHr)) CoUninitialize();
    if (scheduleSelfCleanup) {
        InstallEngine::ScheduleUninstallSelfCleanup();
    }
    return static_cast<int>(msg.wParam);
}
