#include "app/TrayIconService.hpp"

#include "core/ToolbarPositioner.hpp"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace swiftshot {

namespace {

constexpr wchar_t kTrayMenuClass[] = L"SwiftShotTrayPopupMenu";
constexpr int kMenuLogicalW = 168;
constexpr int kMenuPad = 6;
constexpr int kRowH = 30;
constexpr int kSepH = 9;
// 4 normal rows + separator + exit row = 5*30 + 9 + 12 = 171
constexpr int kMenuLogicalH = kMenuPad * 2 + kRowH * 5 + kSepH;

constexpr COLORREF kColorBg = RGB(0x1E, 0x1F, 0x22);
constexpr COLORREF kColorHover = RGB(0x31, 0x33, 0x38);
constexpr COLORREF kColorBorder = RGB(0x31, 0x33, 0x38);
constexpr COLORREF kColorExitHover = RGB(0xDA, 0x37, 0x3C);
constexpr COLORREF kColorText = RGB(0xF2, 0xF3, 0xF5);
constexpr COLORREF kColorTextDisabled = RGB(0x6D, 0x6F, 0x78);
constexpr COLORREF kColorTextDanger = RGB(0xF2, 0x3F, 0x43);
constexpr COLORREF kColorSeparator = RGB(0x3F, 0x41, 0x47);
constexpr COLORREF kColorUpdateAccent = RGB(0x58, 0x65, 0xF2);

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
    bool trackingMouse = false;
    std::vector<MenuItemDef> items;

    HFONT font = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH hoverBrush = nullptr;
    HBRUSH dangerHoverBrush = nullptr;
    HBRUSH sepBrush = nullptr;
    HPEN borderPen = nullptr;

    void DestroyGdiResources() noexcept {
        if (font) {
            DeleteObject(font);
            font = nullptr;
        }
        if (bgBrush) {
            DeleteObject(bgBrush);
            bgBrush = nullptr;
        }
        if (hoverBrush) {
            DeleteObject(hoverBrush);
            hoverBrush = nullptr;
        }
        if (dangerHoverBrush) {
            DeleteObject(dangerHoverBrush);
            dangerHoverBrush = nullptr;
        }
        if (sepBrush) {
            DeleteObject(sepBrush);
            sepBrush = nullptr;
        }
        if (borderPen) {
            DeleteObject(borderPen);
            borderPen = nullptr;
        }
    }

    ~TrayMenuState() {
        DestroyGdiResources();
    }
};

void EnsureMenuGdiResources(TrayMenuState& s) {
    if (!s.bgBrush) {
        s.bgBrush = CreateSolidBrush(kColorBg);
    }
    if (!s.hoverBrush) {
        s.hoverBrush = CreateSolidBrush(kColorHover);
    }
    if (!s.dangerHoverBrush) {
        s.dangerHoverBrush = CreateSolidBrush(kColorExitHover);
    }
    if (!s.sepBrush) {
        s.sepBrush = CreateSolidBrush(kColorSeparator);
    }
    if (!s.borderPen) {
        s.borderPen = CreatePen(PS_SOLID, 1, kColorBorder);
    }
    if (!s.font) {
        const int fontPx = std::max(10, static_cast<int>(std::lround(13.0f * s.dpiScale)));
        s.font = CreateFontW(
            -fontPx,
            0,
            0,
            0,
            FW_MEDIUM,
            FALSE,
            FALSE,
            FALSE,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE,
            L"Segoe UI");
    }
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

void RenderTrayMenu(HDC targetDc, TrayMenuState& s) {
    if (!targetDc || !s.hwnd) return;
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const int pxW = rc.right - rc.left;
    const int pxH = rc.bottom - rc.top;
    if (pxW <= 0 || pxH <= 0) return;

    EnsureMenuGdiResources(s);

    HDC memDc = CreateCompatibleDC(targetDc);
    if (!memDc) return;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pxW;
    bmi.bmiHeader.biHeight = -pxH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(memDc);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, dib);
    HGDIOBJ oldPen = SelectObject(memDc, s.borderPen);
    HGDIOBJ oldBrush = SelectObject(memDc, GetStockObject(HOLLOW_BRUSH));
    HGDIOBJ oldFont = s.font ? SelectObject(memDc, s.font) : nullptr;

    auto scale = [&s](int logical) {
        return static_cast<int>(std::lround(static_cast<float>(logical) * s.dpiScale));
    };

    FillRect(memDc, &rc, s.bgBrush);

    // Subtle 1px outer border.
    const int outerCorner = std::max(2, scale(8));
    RoundRect(memDc, 0, 0, pxW, pxH, outerCorner * 2, outerCorner * 2);

    SetBkMode(memDc, TRANSPARENT);
    const int padX = scale(kMenuPad);
    const int rowCorner = std::max(2, scale(6));
    const int sepThickness = std::max(1, static_cast<int>(std::lround(s.dpiScale)));

    int logicalY = kMenuPad;
    for (size_t i = 0; i < s.items.size(); ++i) {
        const auto& item = s.items[i];
        if (item.isSeparator) {
            const int midY = scale(logicalY) + std::max(1, scale(kSepH) / 2);
            RECT sepRc{scale(12), midY, pxW - scale(12), midY + sepThickness};
            FillRect(memDc, &sepRc, s.sepBrush);
            logicalY += kSepH;
            continue;
        }

        const int rowTop = scale(logicalY);
        const int rowBottom = scale(logicalY + kRowH);
        const bool hovered = (s.hoverIndex == static_cast<int>(i) && item.enabled);

        if (hovered) {
            SelectObject(memDc, GetStockObject(NULL_PEN));
            SelectObject(memDc, item.isDanger ? s.dangerHoverBrush : s.hoverBrush);
            RoundRect(memDc, padX, rowTop, pxW - padX, rowBottom, rowCorner * 2, rowCorner * 2);
        }

        COLORREF fg = kColorText;
        if (!item.enabled) {
            fg = kColorTextDisabled;
        } else if (item.isDanger) {
            fg = hovered ? kColorText : kColorTextDanger;
        } else if (item.isAccent) {
            fg = kColorUpdateAccent;
        }

        SetTextColor(memDc, fg);
        RECT textRc{padX + scale(10), rowTop, pxW - padX - scale(12), rowBottom};
        DrawTextW(
            memDc,
            item.label.c_str(),
            static_cast<int>(item.label.size()),
            &textRc,
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_RTLREADING);

        logicalY += kRowH;
    }

    BitBlt(targetDc, 0, 0, pxW, pxH, memDc, 0, 0, SRCCOPY);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
    SelectObject(memDc, oldBrush);
    SelectObject(memDc, oldPen);
    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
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
            HDC hdc = BeginPaint(hwnd, &ps);
            RenderTrayMenu(hdc, *s);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            const int ly = static_cast<int>(GET_Y_LPARAM(lParam) / s->dpiScale);
            const int hit = HitTestMenuRow(*s, ly);
            if (hit != s->hoverIndex) {
                s->hoverIndex = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (!s->trackingMouse) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) {
                    s->trackingMouse = true;
                }
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            s->trackingMouse = false;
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
            s->DestroyGdiResources();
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
        static HBRUSH s_bgBrush = CreateSolidBrush(kColorBg);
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
    state->items.reserve(6);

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
