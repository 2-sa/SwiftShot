#include "app/TrayIconService.hpp"

#include "core/ToolbarPositioner.hpp"

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace swiftshot {

namespace {

constexpr wchar_t kTrayMenuClass[] = L"SwiftShotTrayPopupMenu";
constexpr int kMenuLogicalW = 168;
constexpr int kMenuPad = 6;
constexpr int kRowH = 30;
constexpr int kSepH = 9;
// 4 normal rows + separator + exit row = 5*30 + 9 + 12 = 171
constexpr int kMenuLogicalH = kMenuPad * 2 + kRowH * 5 + kSepH;

struct MenuItemDef {
    UINT cmd = 0;
    std::wstring label;
    bool isSeparator = false;
    bool enabled = true;
    bool isDanger = false;
    bool isAccent = false;
};

struct TrayMenuState {
    HWND ownerHwnd = nullptr;
    HWND* menuHwndSlot = nullptr;
    HWND hwnd = nullptr;
    float dpiScale = 1.0f;
    int hoverIndex = -1;
    std::vector<MenuItemDef> items;

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> textFmt;
};

struct CachedMenuD2D {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> textFmt;
};

CachedMenuD2D g_menuCache;

void EnsureMenuD2DCache() {
    if (!g_menuCache.d2d) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_menuCache.d2d.GetAddressOf());
    }
    if (!g_menuCache.dwrite) {
        DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(g_menuCache.dwrite.GetAddressOf()));
    }
    if (g_menuCache.dwrite && !g_menuCache.textFmt) {
        g_menuCache.dwrite->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"ar-SA", &g_menuCache.textFmt);
        if (g_menuCache.textFmt) {
            g_menuCache.textFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            g_menuCache.textFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            g_menuCache.textFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void ResetMenuD2DCache() {
    g_menuCache.textFmt.Reset();
    g_menuCache.dwrite.Reset();
    g_menuCache.d2d.Reset();
}

D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a);
}

TaskbarEdge DetectTaskbarEdge(const MONITORINFO& mi) {
    if (mi.rcWork.right < mi.rcMonitor.right) return TaskbarEdge::Right;
    if (mi.rcWork.left > mi.rcMonitor.left) return TaskbarEdge::Left;
    if (mi.rcWork.bottom < mi.rcMonitor.bottom) return TaskbarEdge::Bottom;
    if (mi.rcWork.top > mi.rcMonitor.top) return TaskbarEdge::Top;

    // Fallback for auto-hide taskbar.
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd)) {
        switch (abd.uEdge) {
            case ABE_RIGHT: return TaskbarEdge::Right;
            case ABE_LEFT: return TaskbarEdge::Left;
            case ABE_TOP: return TaskbarEdge::Top;
            case ABE_BOTTOM: return TaskbarEdge::Bottom;
            default: break;
        }
    }
    return TaskbarEdge::Unknown;
}

int HitTestMenuRow(const TrayMenuState& s, int logicalY) {
    int y = kMenuPad;
    for (size_t i = 0; i < s.items.size(); ++i) {
        const int h = s.items[i].isSeparator ? kSepH : kRowH;
        if (!s.items[i].isSeparator && s.items[i].enabled && logicalY >= y && logicalY < y + h) {
            return static_cast<int>(i);
        }
        y += h;
    }
    return -1;
}

void EnsureMenuRt(TrayMenuState& s) {
    if (s.rt || !s.hwnd || !s.d2d) return;
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const UINT32 pxW = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
    const UINT32 pxH = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
    if (SUCCEEDED(s.d2d->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f, 96.0f),
            D2D1::HwndRenderTargetProperties(s.hwnd, D2D1::SizeU(pxW, pxH)),
            &s.rt))) {
        s.rt->CreateSolidColorBrush(Hex(0xFFFFFF), &s.brush);
    }
}

void RenderTrayMenu(TrayMenuState& s) {
    EnsureMenuRt(s);
    if (!s.rt || !s.brush) return;

    s.rt->BeginDraw();
    s.rt->SetTransform(D2D1::Matrix3x2F::Scale(s.dpiScale, s.dpiScale));
    s.rt->Clear(Hex(0x1E1F22));

    // Flat 1px outer border.
    s.brush->SetColor(Hex(0x313338));
    s.rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, kMenuLogicalW - 0.5f, kMenuLogicalH - 0.5f), 8.0f, 8.0f),
        s.brush.Get(), 1.0f);

    float y = static_cast<float>(kMenuPad);
    for (size_t i = 0; i < s.items.size(); ++i) {
        const auto& item = s.items[i];
        if (item.isSeparator) {
            const float midY = y + kSepH * 0.5f;
            s.brush->SetColor(Hex(0x313338));
            s.rt->DrawLine(D2D1::Point2F(12.0f, midY), D2D1::Point2F(kMenuLogicalW - 12.0f, midY), s.brush.Get(), 1.0f);
            y += kSepH;
            continue;
        }

        const D2D1_RECT_F rowRect = D2D1::RectF(
            static_cast<float>(kMenuPad), y,
            static_cast<float>(kMenuLogicalW - kMenuPad), y + static_cast<float>(kRowH));

        if (s.hoverIndex == static_cast<int>(i) && item.enabled) {
            s.brush->SetColor(item.isDanger ? Hex(0xDA373C, 0.25f) : Hex(0x35373C));
            s.rt->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 6.0f, 6.0f), s.brush.Get());
        }

        D2D1_COLOR_F fg = Hex(0xF2F3F5);
        if (!item.enabled) fg = Hex(0x6D6F78);
        else if (item.isDanger) fg = Hex(0xF23F43);
        else if (item.isAccent) fg = Hex(0x57F287);

        s.brush->SetColor(fg);
        if (s.textFmt) {
            const D2D1_RECT_F textRect = D2D1::RectF(rowRect.left + 10.0f, rowRect.top, rowRect.right - 12.0f, rowRect.bottom);
            s.rt->DrawTextW(
                item.label.c_str(),
                static_cast<UINT32>(item.label.size()),
                s.textFmt.Get(),
                textRect,
                s.brush.Get());
        }

        y += kRowH;
    }

    if (s.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        s.brush.Reset();
        s.rt.Reset();
    }
}

LRESULT CALLBACK TrayMenuWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrayMenuState* s = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        s = static_cast<TrayMenuState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
        s->hwnd = hwnd;
    } else {
        s = reinterpret_cast<TrayMenuState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (!s) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            RenderTrayMenu(*s);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            if (!s->rt) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                static HBRUSH s_eraseBrush = CreateSolidBrush(RGB(0x1E, 0x1F, 0x22));
                FillRect(hdc, &rc, s_eraseBrush);
            }
            return 1;
        case WM_MOUSEMOVE: {
            const int ly = static_cast<int>(GET_Y_LPARAM(lParam) / s->dpiScale);
            const int hit = HitTestMenuRow(*s, ly);
            if (hit != s->hoverIndex) {
                s->hoverIndex = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (s->hoverIndex != -1) {
                s->hoverIndex = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const int ly = static_cast<int>(GET_Y_LPARAM(lParam) / s->dpiScale);
            const int hit = HitTestMenuRow(*s, ly);
            if (hit >= 0 && hit < static_cast<int>(s->items.size())) {
                const UINT cmd = s->items[static_cast<size_t>(hit)].cmd;
                HWND owner = s->ownerHwnd;
                DestroyWindow(hwnd);
                if (owner && IsWindow(owner)) {
                    PostMessageW(owner, WM_COMMAND, MAKEWPARAM(cmd, 0), 0);
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_NCDESTROY:
            if (s->menuHwndSlot && *s->menuHwndSlot == hwnd) {
                *s->menuHwndSlot = nullptr;
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            delete s;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

TrayIconService::~TrayIconService() {
    Destroy();
}

bool TrayIconService::Create(HWND hwnd, HICON icon) {
    Destroy();
    _hwnd = hwnd;
    _icon = icon;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = CallbackMessage;
    nid.hIcon = icon;
    wcsncpy_s(nid.szTip, _tooltip.c_str(), _TRUNCATE);

    _added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    return _added;
}

bool TrayIconService::Recreate() {
    if (!_hwnd || !_icon) {
        return false;
    }
    _added = false;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = _hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = CallbackMessage;
    nid.hIcon = _icon;
    wcsncpy_s(nid.szTip, _tooltip.c_str(), _TRUNCATE);
    _added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    return _added;
}

void TrayIconService::SetTooltip(const std::wstring& tooltip) {
    _tooltip = tooltip.empty() ? L"SwiftShot" : tooltip;
    if (!_added || !_hwnd) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = _hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    wcsncpy_s(nid.szTip, _tooltip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIconService::CloseMenu() {
    if (_menuHwnd && IsWindow(_menuHwnd)) {
        DestroyWindow(_menuHwnd);
    }
    _menuHwnd = nullptr;
}

void TrayIconService::Destroy() {
    CloseMenu();
    if (_added && _hwnd) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = _hwnd;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    _added = false;
    _hwnd = nullptr;
    _icon = nullptr;
    ResetMenuD2DCache();
}

void TrayIconService::ShowMenu() {
    if (!_hwnd) {
        return;
    }
    CloseMenu();

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = TrayMenuWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        static HBRUSH s_bgBrush = CreateSolidBrush(RGB(0x1E, 0x1F, 0x22));
        wc.hbrBackground = s_bgBrush;
        wc.lpszClassName = kTrayMenuClass;
        if (!RegisterClassExW(&wc)) {
            return;
        }
        registered = true;
    }

    auto* state = new TrayMenuState();
    state->ownerHwnd = _hwnd;
    state->menuHwndSlot = &_menuHwnd;

    // Authentic /arabic-ui microcopy (المصدر، إيجاز بدون فراغات زائدة).
    state->items.push_back(MenuItemDef{CmdCapture, L"التقاط", false, true, false, false});
    state->items.push_back(MenuItemDef{CmdCaptureFullScreen, L"الشاشة كاملة", false, true, false, false});
    state->items.push_back(MenuItemDef{CmdSettings, L"الإعدادات", false, true, false, false});

    if (_updateBusy) {
        state->items.push_back(MenuItemDef{
            CmdUpdate,
            _busyLabel.empty() ? L"جارٍ التحديث..." : _busyLabel,
            false, false, false, false});
    } else if (!_availableTag.empty()) {
        state->items.push_back(MenuItemDef{
            CmdUpdate,
            L"تحديث إلى " + _availableTag,
            false, true, false, true});
    } else {
        state->items.push_back(MenuItemDef{
            CmdUpdate,
            L"التحقق من التحديثات",
            false, true, false, false});
    }

    state->items.push_back(MenuItemDef{0, L"", true, false, false, false});
    state->items.push_back(MenuItemDef{CmdExit, L"خروج", false, true, true, false});

    EnsureMenuD2DCache();
    state->d2d = g_menuCache.d2d;
    state->dwrite = g_menuCache.dwrite;
    state->textFmt = g_menuCache.textFmt;

    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR hMon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);

    const UINT sysDpi = GetDpiForSystem();
    state->dpiScale = (sysDpi > 0) ? (static_cast<float>(sysDpi) / 96.0f) : 1.0f;
    const int physW = static_cast<int>(kMenuLogicalW * state->dpiScale);
    const int physH = static_cast<int>(kMenuLogicalH * state->dpiScale);
    const IntRect workArea{
        mi.rcWork.left,
        mi.rcWork.top,
        mi.rcWork.right - mi.rcWork.left,
        mi.rcWork.bottom - mi.rcWork.top,
    };
    const TaskbarEdge edge = DetectTaskbarEdge(mi);
    const IntRect rect = ToolbarPositioner::ComputeTrayMenuRect(
        cursor.x, cursor.y, workArea, edge, physW, physH, static_cast<int>(6 * state->dpiScale));

    HWND popup = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kTrayMenuClass,
        L"",
        WS_POPUP,
        rect.x, rect.y, rect.width, rect.height,
        _hwnd, nullptr, hInst, state);
    if (!popup) {
        delete state;
        return;
    }

    _menuHwnd = popup;
    // Match the actual monitor DPI for mixed-DPI multi-monitor setups.
    const UINT winDpi = GetDpiForWindow(popup);
    if (winDpi > 0 && winDpi != sysDpi) {
        state->dpiScale = static_cast<float>(winDpi) / 96.0f;
        const int scaledW = static_cast<int>(kMenuLogicalW * state->dpiScale);
        const int scaledH = static_cast<int>(kMenuLogicalH * state->dpiScale);
        const IntRect scaledRect = ToolbarPositioner::ComputeTrayMenuRect(
            cursor.x, cursor.y, workArea, edge, scaledW, scaledH, static_cast<int>(6 * state->dpiScale));
        SetWindowPos(popup, HWND_TOPMOST, scaledRect.x, scaledRect.y, scaledRect.width, scaledRect.height, SWP_NOACTIVATE);
    }
    const DWORD darkMode = 1; // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(popup, 20, &darkMode, sizeof(darkMode));
    const DWORD cornerPref = 2; // DWMWCP_ROUND on Windows 11
    DwmSetWindowAttribute(popup, 33, &cornerPref, sizeof(cornerPref));
    RenderTrayMenu(*state);
    ShowWindow(popup, SW_SHOW);
    UpdateWindow(popup);
    SetForegroundWindow(popup);
    SetFocus(popup);
}

void TrayIconService::ShowNotification(const std::wstring& title, const std::wstring& message) {
    if (!_added || !_hwnd || !_notificationsEnabled) {
        return;
    }
    _updateBalloonActive = false;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = _hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, message.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIconService::ShowUpdateNotification(const std::wstring& title, const std::wstring& message) {
    if (!_added || !_hwnd || !_notificationsEnabled) {
        return;
    }
    _updateBalloonActive = true;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = _hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, message.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIconService::SetAvailableUpdate(const std::wstring& tagName) {
    _availableTag = tagName;
}

void TrayIconService::SetUpdateBusy(bool isBusy, const std::wstring& label) {
    _updateBusy = isBusy;
    _busyLabel = label;
}

} // namespace swiftshot
