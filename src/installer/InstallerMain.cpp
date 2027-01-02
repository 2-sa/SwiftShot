#include "installer/InstallEngine.hpp"
#include "installer/Resource.h"

#include <Windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using swiftshot::installer::InstallEngine;
using swiftshot::installer::InstallResult;

namespace {

constexpr wchar_t kClassName[] = L"SwiftShotSetupSplash";
constexpr UINT kMsgProgress = WM_APP + 1;
constexpr UINT kMsgDone = WM_APP + 2;

// Discord dark palette.
constexpr COLORREF kColBg = RGB(0x1E, 0x1F, 0x22);
constexpr COLORREF kColSurface = RGB(0x2B, 0x2D, 0x31);
constexpr COLORREF kColBorder = RGB(0x31, 0x33, 0x38);
constexpr COLORREF kColAccent = RGB(0x58, 0x65, 0xF2);
constexpr COLORREF kColSuccess = RGB(0x57, 0xF2, 0x87);
constexpr COLORREF kColError = RGB(0xF2, 0x3F, 0x43);
constexpr COLORREF kColTextPrimary = RGB(0xF2, 0xF3, 0xF5);
constexpr COLORREF kColTextMuted = RGB(0x94, 0x9B, 0xA4);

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

    // Cached GDI resources (rebuilt on DPI / size change).
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    HBITMAP oldDib = nullptr;
    int bufW = 0;
    int bufH = 0;
    HFONT titleFont = nullptr;
    HFONT statusFont = nullptr;
    HFONT errFont = nullptr;
    HICON appIcon = nullptr;
    float cachedDpiScale = 0.0f;

    void ReleaseSurface() {
        if (memDc) {
            if (oldDib) {
                SelectObject(memDc, oldDib);
                oldDib = nullptr;
            }
            DeleteDC(memDc);
            memDc = nullptr;
        }
        if (dib) {
            DeleteObject(dib);
            dib = nullptr;
        }
        bufW = 0;
        bufH = 0;
    }

    void ReleaseDpiResources() {
        if (titleFont) {
            DeleteObject(titleFont);
            titleFont = nullptr;
        }
        if (statusFont) {
            DeleteObject(statusFont);
            statusFont = nullptr;
        }
        if (errFont) {
            DeleteObject(errFont);
            errFont = nullptr;
        }
        if (appIcon) {
            DestroyIcon(appIcon);
            appIcon = nullptr;
        }
        cachedDpiScale = 0.0f;
    }

    ~SplashState() {
        ReleaseSurface();
        ReleaseDpiResources();
    }
};

SplashState* g_state = nullptr;

int ScalePx(float dip, float scale) {
    return static_cast<int>(std::lround(dip * scale));
}

HFONT CreateUiFont(float dipSize, int weight, float scale) {
    const int pxHeight = -std::max(1, ScalePx(dipSize, scale));
    return CreateFontW(
        pxHeight, 0, 0, 0, weight,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
}

void EnsureDpiResources(SplashState& s) {
    if (s.titleFont && std::fabs(s.cachedDpiScale - s.dpiScale) < 0.001f) {
        return;
    }
    s.ReleaseDpiResources();
    s.titleFont = CreateUiFont(20.0f, FW_BOLD, s.dpiScale);
    s.statusFont = CreateUiFont(12.5f, FW_MEDIUM, s.dpiScale);
    s.errFont = CreateUiFont(10.5f, FW_NORMAL, s.dpiScale);
    const int iconPx = std::max(16, ScalePx(68.0f, s.dpiScale));
    s.appIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDI_INSTALLER),
        IMAGE_ICON, iconPx, iconPx, LR_DEFAULTCOLOR));
    s.cachedDpiScale = s.dpiScale;
}

bool EnsureBackBuffer(SplashState& s, HDC targetDc, int pxW, int pxH) {
    if (s.memDc && s.dib && s.bufW == pxW && s.bufH == pxH) {
        return true;
    }
    s.ReleaseSurface();
    s.memDc = CreateCompatibleDC(targetDc);
    if (!s.memDc) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pxW;
    bmi.bmiHeader.biHeight = -pxH; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    s.dib = CreateDIBSection(targetDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!s.dib) {
        DeleteDC(s.memDc);
        s.memDc = nullptr;
        return false;
    }
    s.oldDib = static_cast<HBITMAP>(SelectObject(s.memDc, s.dib));
    s.bufW = pxW;
    s.bufH = pxH;
    return true;
}

void DrawRoundedBox(HDC dc, int x, int y, int w, int h, int radius, COLORREF fill, bool doFill, COLORREF stroke, int strokeWidth) {
    HBRUSH brush = doFill ? CreateSolidBrush(fill) : nullptr;
    HPEN pen = (strokeWidth > 0) ? CreatePen(PS_SOLID, strokeWidth, stroke) : nullptr;

    HGDIOBJ oldBrush = SelectObject(dc, brush ? static_cast<HGDIOBJ>(brush) : GetStockObject(NULL_BRUSH));
    HGDIOBJ oldPen = SelectObject(dc, pen ? static_cast<HGDIOBJ>(pen) : GetStockObject(NULL_PEN));

    const int diam = std::max(0, radius * 2);
    RoundRect(dc, x, y, x + w, y + h, diam, diam);

    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    if (pen) DeleteObject(pen);
    if (brush) DeleteObject(brush);
}

void RenderSplash(SplashState& s, HDC targetDc) {
    if (!s.hwnd || !targetDc) return;

    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const int pxW = std::max<int>(1, static_cast<int>(rc.right - rc.left));
    const int pxH = std::max<int>(1, static_cast<int>(rc.bottom - rc.top));

    if (!EnsureBackBuffer(s, targetDc, pxW, pxH)) return;
    EnsureDpiResources(s);

    HDC dc = s.memDc;
    const float sc = s.dpiScale;
    auto S = [sc](float dip) { return ScalePx(dip, sc); };

    // Fill background.
    HBRUSH bgBrush = CreateSolidBrush(kColBg);
    RECT fullRc{0, 0, pxW, pxH};
    FillRect(dc, &fullRc, bgBrush);
    DeleteObject(bgBrush);

    // Outer border.
    const int borderW = std::max(1, S(1.0f));
    DrawRoundedBox(dc, 0, 0, pxW, pxH, S(12.0f), kColBg, false, kColBorder, borderW);

    // App icon.
    if (!s.uninstallMode && s.appIcon) {
        const int iconSize = S(68.0f);
        DrawIconEx(dc, S(126.0f), S(44.0f), s.appIcon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
    }

    SetBkMode(dc, TRANSPARENT);

    // Title.
    const float titleY = s.uninstallMode ? 36.0f : 126.0f;
    if (s.titleFont) {
        HGDIOBJ oldFont = SelectObject(dc, s.titleFont);
        SetTextColor(dc, kColTextPrimary);
        RECT titleRc{S(20.0f), S(titleY), pxW - S(20.0f), S(titleY + 30.0f)};
        DrawTextW(dc, L"SwiftShot", -1, &titleRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, oldFont);
    }

    // Status line (Arabic RTL).
    const float statusY = titleY + 34.0f;
    if (s.statusFont) {
        HGDIOBJ oldFont = SelectObject(dc, s.statusFont);
        SetTextColor(dc, kColTextMuted);
        RECT statusRc{S(20.0f), S(statusY), pxW - S(20.0f), S(statusY + 24.0f)};
        DrawTextW(
            dc, s.status.c_str(), static_cast<int>(s.status.size()), &statusRc,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_RTLREADING | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, oldFont);
    }

    // Progress bar.
    const float barY = statusY + 38.0f;
    const float barW = static_cast<float>(s.width) - 80.0f;
    const int barX = S(40.0f);
    const int barTop = S(barY);
    const int barPxW = std::max(1, S(barW));
    const int barPxH = std::max(4, S(5.0f));
    const int barRadius = std::max(2, barPxH / 2);

    DrawRoundedBox(dc, barX, barTop, barPxW, barPxH, barRadius, kColBorder, true, kColBorder, 1);

    const float clampedPct = static_cast<float>(std::clamp(s.percent, 0, 100)) / 100.0f;
    const int fillPxW = std::clamp(S(std::max(8.0f, barW * clampedPct)), 1, barPxW);
    const COLORREF fillColor = s.failed
        ? kColError
        : (s.finished ? kColSuccess : kColAccent);
    DrawRoundedBox(dc, barX, barTop, fillPxW, barPxH, barRadius, fillColor, true, fillColor, 1);

    // Error details + close button.
    if (s.failed) {
        if (s.errFont) {
            HGDIOBJ oldFont = SelectObject(dc, s.errFont);
            SetTextColor(dc, kColError);
            RECT errRc{S(20.0f), S(barY + 14.0f), pxW - S(20.0f), S(barY + 34.0f)};
            DrawTextW(
                dc, s.errorText.c_str(), static_cast<int>(s.errorText.size()), &errRc,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_RTLREADING | DT_NOPREFIX | DT_END_ELLIPSIS);

            SetTextColor(dc, kColTextMuted);
            RECT detRc{S(20.0f), S(barY + 34.0f), pxW - S(20.0f), S(barY + 62.0f)};
            DrawTextW(
                dc, s.errorDetail.c_str(), static_cast<int>(s.errorDetail.size()), &detRc,
                DT_CENTER | DT_TOP | DT_WORDBREAK | DT_RTLREADING | DT_NOPREFIX);
            SelectObject(dc, oldFont);
        }

        const float btnY = static_cast<float>(s.height) - 46.0f;
        DrawRoundedBox(dc, S(110.0f), S(btnY), S(100.0f), S(30.0f), S(8.0f), kColSurface, true, kColBorder, borderW);

        if (s.statusFont) {
            HGDIOBJ oldFont = SelectObject(dc, s.statusFont);
            SetTextColor(dc, kColTextPrimary);
            RECT btnRc{S(110.0f), S(btnY), S(210.0f), S(btnY + 30.0f)};
            DrawTextW(dc, L"إغلاق", 5, &btnRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_RTLREADING | DT_NOPREFIX);
            SelectObject(dc, oldFont);
        }
    }

    BitBlt(targetDc, 0, 0, pxW, pxH, dc, 0, 0, SRCCOPY);
}

LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (g_state) RenderSplash(*g_state, hdc);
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
                        g_state->ReleaseSurface();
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
                g_state->ReleaseSurface();
                g_state->ReleaseDpiResources();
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

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SplashWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_INSTALLER));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    static HBRUSH s_bgBrush = CreateSolidBrush(kColBg);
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
        g_state = nullptr;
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
            ? InstallEngine::Uninstall(progress)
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

    state.ReleaseSurface();
    state.ReleaseDpiResources();
    g_state = nullptr;
    if (SUCCEEDED(coHr)) CoUninitialize();
    return static_cast<int>(msg.wParam);
}
