#include "app/SettingsWindow.hpp"
#include "app/Resource.h"

#include <ShObjIdl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace swiftshot {

namespace {

constexpr wchar_t kSettingsClassName[] = L"SwiftShotSettingsWindow";
constexpr int kWinW = 420;
constexpr int kWinH = 334;

D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a);
}

D2D1_RECT_F Rc(float x, float y, float w, float h) {
    return D2D1::RectF(x, y, x + w, y + h);
}

bool Contains(const D2D1_RECT_F& r, int x, int y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

// RTL logical rectangles inside compact 420x286 flat dark card.
const D2D1_RECT_F kCloseBtn   = Rc(14, 10, 26, 26);
const D2D1_RECT_F kTab0       = Rc(336, 46, 68, 28); // عام
const D2D1_RECT_F kTab1       = Rc(246, 46, 84, 28); // الاختصارات
const D2D1_RECT_F kTab2       = Rc(170, 46, 70, 28); // الصيغة
const D2D1_RECT_F kTab3       = Rc(90, 46, 74, 28);  // التحديث
const D2D1_RECT_F kBrowseBtn  = Rc(16, 120, 76, 32);
const D2D1_RECT_F kStartupRow = Rc(16, 166, 388, 40);
const D2D1_RECT_F kNotifRow   = Rc(16, 214, 388, 40);

const D2D1_RECT_F kHotkeyBox  = Rc(168, 120, 236, 34);
const D2D1_RECT_F kResetBtn   = Rc(16, 120, 142, 34);

const D2D1_RECT_F kFmtPngCard = Rc(215, 120, 189, 70);
const D2D1_RECT_F kFmtJpgCard = Rc(16, 120, 189, 70);

const D2D1_RECT_F kUpdateCard    = Rc(16, 104, 388, 66);
const D2D1_RECT_F kUpdateBtn     = Rc(28, 122, 124, 30);
const D2D1_RECT_F kAutoUpdateRow = Rc(16, 180, 388, 40);

const D2D1_RECT_F kSaveBtn    = Rc(16, 286, 84, 32);
const D2D1_RECT_F kCancelBtn  = Rc(108, 286, 74, 32);

} // namespace

SettingsWindow::SettingsWindow(
    const AppSettings& currentSettings,
    std::wstring currentVersionLabel,
    std::optional<UpdateReleaseInfo> initialAvailableUpdate,
    std::function<UpdateCheckResult()> onCheckUpdate,
    std::function<bool(const UpdateReleaseInfo&, const std::function<void(int)>&, std::wstring&)> onInstallUpdate,
    std::function<void(bool)> onHotkeyListeningChanged,
    std::function<void(const AppSettings&)> onSaved,
    std::function<void()> onClosed)
    : _settings(currentSettings)
    , _versionLabel(std::move(currentVersionLabel))
    , _availableUpdate(std::move(initialAvailableUpdate))
    , _onCheckUpdate(std::move(onCheckUpdate))
    , _onInstallUpdate(std::move(onInstallUpdate))
    , _onHotkeyListeningChanged(std::move(onHotkeyListeningChanged))
    , _onSaved(std::move(onSaved))
    , _onClosed(std::move(onClosed))
    , _aliveState(std::make_shared<AliveState>()) {
    if (_availableUpdate) {
        _updateStatus = L"يتوفر إصدار جديد (" + Utf8ToWide(_availableUpdate->tagName) + L")";
    } else {
        _updateStatus = L"أنت على أحدث إصدار";
    }
}

SettingsWindow::~SettingsWindow() {
    SetListeningHotkey(false);
    {
        std::lock_guard<std::mutex> lock(_aliveState->mtx);
        _aliveState->alive = false;
        _aliveState->hwnd = nullptr;
    }
    if (_hwnd && !_destroying) {
        _destroying = true;
        _onClosed = nullptr; // Do not re-enter owner's reset() during destructor.
        SetWindowLongPtrW(_hwnd, GWLP_USERDATA, 0);
        DestroyWindow(_hwnd);
        _hwnd = nullptr;
    }
    if (_editFont) {
        DeleteObject(_editFont);
        _editFont = nullptr;
    }
    if (_editBgBrush) {
        DeleteObject(_editBgBrush);
        _editBgBrush = nullptr;
    }
}

bool SettingsWindow::Show(HWND owner) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = hInst;
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_SWIFTSHOT));
        wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        static HBRUSH s_bgBrush = CreateSolidBrush(RGB(0x1E, 0x1F, 0x22));
        wc.hbrBackground = s_bgBrush;
        wc.lpszClassName = kSettingsClassName;
        if (!RegisterClassExW(&wc)) {
            return false;
        }
        registered = true;
    }

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, _d2dFactory.GetAddressOf());
    DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(_dwriteFactory.GetAddressOf()));

    if (_dwriteFactory) {
        _dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"ar-SA", &_titleFmt);
        _dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"ar-SA", &_bodyFmt);
        _dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.2f, L"ar-SA", &_smallFmt);
        _dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"ar-SA", &_centerFmt);
        if (_titleFmt) {
            _titleFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            _titleFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            _titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (_bodyFmt) {
            _bodyFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            _bodyFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            _bodyFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (_smallFmt) {
            _smallFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            _smallFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            _smallFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (_centerFmt) {
            _centerFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
            _centerFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            _centerFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    const UINT sysDpi = GetDpiForSystem();
    _dpiScale = (sysDpi > 0) ? (static_cast<float>(sysDpi) / 96.0f) : 1.0f;
    const int physW = static_cast<int>(kWinW * _dpiScale);
    const int physH = static_cast<int>(kWinH * _dpiScale);
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR hMon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);
    const int monW = mi.rcWork.right - mi.rcWork.left;
    const int monH = mi.rcWork.bottom - mi.rcWork.top;
    const int sx = mi.rcWork.left + (monW - physW) / 2;
    const int sy = mi.rcWork.top + (monH - physH) / 2;

    _hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kSettingsClassName,
        L"إعدادات SwiftShot",
        WS_POPUP,
        sx, sy, physW, physH,
        owner, nullptr, hInst, this);
    if (!_hwnd) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(_aliveState->mtx);
        _aliveState->hwnd = _hwnd;
        _aliveState->alive = true;
    }

    // Match the target monitor's DPI before final sizing (PerMonitorV2).
    const UINT winDpi = GetDpiForWindow(_hwnd);
    if (winDpi > 0) {
        _dpiScale = static_cast<float>(winDpi) / 96.0f;
        const int scaledW = static_cast<int>(kWinW * _dpiScale);
        const int scaledH = static_cast<int>(kWinH * _dpiScale);
        const int nsx = mi.rcWork.left + (monW - scaledW) / 2;
        const int nsy = mi.rcWork.top + (monH - scaledH) / 2;
        SetWindowPos(_hwnd, nullptr, nsx, nsy, scaledW, scaledH, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // Dark mode and native rounded corners on Windows 11.
    const DWORD darkMode = 1; // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(_hwnd, 20, &darkMode, sizeof(darkMode));
    const DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(_hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &cornerPref, sizeof(cornerPref));

    _editFont = CreateFontW(
        -static_cast<int>(14 * _dpiScale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    _editBgBrush = CreateSolidBrush(RGB(0x2B, 0x2D, 0x31));

    _saveDirEdit = CreateWindowExW(
        0, L"EDIT", _settings.saveDirectory.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        static_cast<int>(108 * _dpiScale),
        static_cast<int>(125 * _dpiScale),
        static_cast<int>(288 * _dpiScale),
        static_cast<int>(22 * _dpiScale),
        _hwnd, nullptr, hInst, nullptr);
    if (_saveDirEdit && _editFont) {
        SendMessageW(_saveDirEdit, WM_SETFONT, reinterpret_cast<WPARAM>(_editFont), TRUE);
    }

    UpdateChildControls();
    Render();
    ShowWindow(_hwnd, SW_SHOW);
    UpdateWindow(_hwnd);
    SetForegroundWindow(_hwnd);
    return true;
}

void SettingsWindow::FocusIfOpen() {
    if (_hwnd) {
        ShowWindow(_hwnd, SW_RESTORE);
        SetForegroundWindow(_hwnd);
    }
}

bool SettingsWindow::CreateDeviceResources() {
    if (_rt) return true;
    if (!_hwnd || !_d2dFactory) return false;
    RECT rc{};
    GetClientRect(_hwnd, &rc);
    const UINT32 pxW = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
    const UINT32 pxH = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
    HRESULT hr = _d2dFactory->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f),
        D2D1::HwndRenderTargetProperties(_hwnd, D2D1::SizeU(pxW, pxH)),
        &_rt);
    if (FAILED(hr)) return false;
    _rt->CreateSolidColorBrush(Hex(0xFFFFFF), &_brush);
    return true;
}

void SettingsWindow::DiscardDeviceResources() {
    _brush.Reset();
    _rt.Reset();
}

LRESULT CALLBACK SettingsWindow::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->_hwnd = hwnd;
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(_hwnd, &ps);
            Render();
            EndPaint(_hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            if (!_rt) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                RECT rc{};
                GetClientRect(_hwnd, &rc);
                static HBRUSH s_eraseBrush = CreateSolidBrush(RGB(0x1E, 0x1F, 0x22));
                FillRect(hdc, &rc, s_eraseBrush);
            }
            return 1;
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(0xF2, 0xF3, 0xF5));
            SetBkColor(hdc, RGB(0x2B, 0x2D, 0x31));
            return reinterpret_cast<LRESULT>(_editBgBrush);
        }
        case WM_LBUTTONDOWN: {
            const float scale = (_dpiScale > 0.0f) ? _dpiScale : 1.0f;
            const int x = static_cast<int>(GET_X_LPARAM(lParam) / scale);
            const int y = static_cast<int>(GET_Y_LPARAM(lParam) / scale);
            if (y < 42 && !Contains(kCloseBtn, x, y)) {
                ReleaseCapture();
                SendMessageW(_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
            OnLButtonDown(x, y);
            return 0;
        }
        case WM_MOUSEMOVE: {
            const float scale = (_dpiScale > 0.0f) ? _dpiScale : 1.0f;
            OnMouseMove(
                static_cast<int>(GET_X_LPARAM(lParam) / scale),
                static_cast<int>(GET_Y_LPARAM(lParam) / scale));
            if (!_trackingMouseLeave) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = _hwnd;
                if (TrackMouseEvent(&tme)) {
                    _trackingMouseLeave = true;
                }
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            _trackingMouseLeave = false;
            if (_hoverId != -1) {
                _hoverId = -1;
                InvalidateRect(_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && _listeningHotkey) {
                SetListeningHotkey(false);
                InvalidateRect(_hwnd, nullptr, FALSE);
            }
            break;
        case WM_KEYDOWN:
            OnKeyDown(wParam);
            return 0;
        case WM_SYSKEYDOWN:
            if (_listeningHotkey) {
                OnKeyDown(wParam);
                return 0;
            }
            break;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            // Windows delivers PrintScreen (VK_SNAPSHOT) only on KEYUP, never KEYDOWN.
            if (_listeningHotkey && wParam == VK_SNAPSHOT) {
                OnKeyDown(wParam);
                return 0;
            }
            break;
        case MsgUpdateCheckDone: {
            auto* res = reinterpret_cast<UpdateCheckResult*>(lParam);
            _updateBusy = false;
            if (res) {
                if (res->status == UpdateCheckStatus::UpdateAvailable && res->release) {
                    _availableUpdate = *res->release;
                    _updateStatus = L"يتوفر إصدار جديد (" + Utf8ToWide(_availableUpdate->tagName) + L")";
                } else if (res->status == UpdateCheckStatus::UpToDate) {
                    _availableUpdate.reset();
                    _updateStatus = L"أنت على أحدث إصدار";
                } else {
                    _updateStatus = res->errorMessage.empty() ? L"تعذّر التحقق من التحديث" : res->errorMessage;
                }
                delete res;
            }
            InvalidateRect(_hwnd, nullptr, FALSE);
            return 0;
        }
        case MsgUpdateProgress: {
            const int pct = static_cast<int>(wParam);
            _updateStatus = L"جارٍ تنزيل التحديث... " + std::to_wstring(pct) + L"%";
            InvalidateRect(_hwnd, nullptr, FALSE);
            return 0;
        }
        case MsgUpdateInstallDone: {
            auto* err = reinterpret_cast<std::wstring*>(lParam);
            _updateBusy = false;
            if (wParam == 0 && err) {
                _updateStatus = err->empty() ? L"تعذّر تنزيل التحديث" : *err;
            }
            delete err;
            InvalidateRect(_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wParam);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(
                    _hwnd, nullptr,
                    suggested->left, suggested->top,
                    suggested->right - suggested->left,
                    suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            ApplyDpiScale(newDpi);
            return 0;
        }
        case WM_CLOSE:
            if (_modalDialogOpen) {
                return 0;
            }
            CloseDialog();
            return 0;
        case WM_NCDESTROY: {
            SetListeningHotkey(false);
            {
                std::lock_guard<std::mutex> lock(_aliveState->mtx);
                _aliveState->alive = false;
                _aliveState->hwnd = nullptr;
            }
            SetWindowLongPtrW(_hwnd, GWLP_USERDATA, 0);
            DiscardDeviceResources();
            _titleFmt.Reset();
            _bodyFmt.Reset();
            _smallFmt.Reset();
            _centerFmt.Reset();
            _dwriteFactory.Reset();
            _d2dFactory.Reset();
            _hwnd = nullptr;
            _saveDirEdit = nullptr;
            auto cb = std::move(_onClosed);
            if (cb) cb();
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(_hwnd, msg, wParam, lParam);
}

void SettingsWindow::UpdateChildControls() {
    if (_saveDirEdit) {
        ShowWindow(_saveDirEdit, _activeTab == 0 ? SW_SHOW : SW_HIDE);
    }
}

void SettingsWindow::SetListeningHotkey(bool listening) {
    if (_listeningHotkey == listening) {
        return;
    }
    _listeningHotkey = listening;
    if (_onHotkeyListeningChanged) {
        _onHotkeyListeningChanged(listening);
    }
}

void SettingsWindow::ApplyDpiScale(UINT dpi) {
    if (dpi == 0) {
        return;
    }
    _dpiScale = static_cast<float>(dpi) / 96.0f;
    DiscardDeviceResources();
    if (_editFont) {
        DeleteObject(_editFont);
    }
    _editFont = CreateFontW(
        -static_cast<int>(14 * _dpiScale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (_saveDirEdit) {
        if (_editFont) {
            SendMessageW(_saveDirEdit, WM_SETFONT, reinterpret_cast<WPARAM>(_editFont), TRUE);
        }
        MoveWindow(
            _saveDirEdit,
            static_cast<int>(108 * _dpiScale),
            static_cast<int>(125 * _dpiScale),
            static_cast<int>(288 * _dpiScale),
            static_cast<int>(22 * _dpiScale),
            TRUE);
    }
    if (_hwnd) {
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void SettingsWindow::Render() {
    if (!CreateDeviceResources() || !_rt || !_brush) return;
    _rt->BeginDraw();
    _rt->SetTransform(D2D1::Matrix3x2F::Scale(_dpiScale, _dpiScale));
    _rt->Clear(Hex(0x1E1F22));

    auto fillRound = [&](const D2D1_RECT_F& r, float rad, D2D1_COLOR_F c) {
        _brush->SetColor(c);
        _rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), _brush.Get());
    };
    auto strokeRound = [&](const D2D1_RECT_F& r, float rad, D2D1_COLOR_F c, float w = 1.0f) {
        _brush->SetColor(c);
        _rt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), _brush.Get(), w);
    };
    auto drawTxt = [&](const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, D2D1_COLOR_F c) {
        if (!fmt) return;
        _brush->SetColor(c);
        _rt->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), fmt, r, _brush.Get());
    };

    // Outer border.
    strokeRound(Rc(0.5f, 0.5f, kWinW - 1.0f, kWinH - 1.0f), 10.0f, Hex(0x313338), 1.0f);

    // Header.
    drawTxt(L"إعدادات SwiftShot", Rc(48, 8, 356, 30), _titleFmt.Get(), Hex(0xF2F3F5));
    if (_hoverId == 0) {
        fillRound(kCloseBtn, 6.0f, Hex(0xDA373C));
    }
    drawTxt(L"✕", kCloseBtn, _centerFmt.Get(), _hoverId == 0 ? Hex(0xFFFFFF) : Hex(0x949BA4));

    // Tabs.
    auto drawTab = [&](const D2D1_RECT_F& r, const wchar_t* label, int idx) {
        if (_activeTab == idx) {
            fillRound(r, 6.0f, Hex(0x2B2D31));
        }
        drawTxt(label, r, _centerFmt.Get(), _activeTab == idx ? Hex(0xF2F3F5) : Hex(0x949BA4));
    };
    drawTab(kTab0, L"عام", 0);
    drawTab(kTab1, L"الاختصارات", 1);
    drawTab(kTab2, L"الصيغة", 2);
    drawTab(kTab3, L"التحديث", 3);
    if (_availableUpdate) {
        _brush->SetColor(Hex(0x57F287));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kTab3.left + 8.0f, kTab3.top + 8.0f), 3.2f, 3.2f), _brush.Get());
    }

    // Divider below tabs.
    _brush->SetColor(Hex(0x313338));
    _rt->DrawLine(D2D1::Point2F(0, 82), D2D1::Point2F(kWinW, 82), _brush.Get(), 1.0f);

    // Content.
    if (_activeTab == 0) {
        drawTxt(L"مجلد الحفظ الافتراضي", Rc(16, 94, 388, 22), _smallFmt.Get(), Hex(0x949BA4));
        fillRound(Rc(100, 120, 304, 32), 8.0f, Hex(0x2B2D31));
        strokeRound(Rc(100, 120, 304, 32), 8.0f, Hex(0x313338));

        fillRound(kBrowseBtn, 8.0f, _hoverId == 1 ? Hex(0x35373C) : Hex(0x2B2D31));
        strokeRound(kBrowseBtn, 8.0f, Hex(0x313338));
        drawTxt(L"استعراض", kBrowseBtn, _centerFmt.Get(), Hex(0xF2F3F5));

        // Start with Windows toggle row.
        fillRound(kStartupRow, 8.0f, Hex(0x2B2D31));
        strokeRound(kStartupRow, 8.0f, Hex(0x313338));
        drawTxt(L"التشغيل تلقائياً مع ويندوز", Rc(72, 166, 320, 40), _bodyFmt.Get(), Hex(0xF2F3F5));

        const D2D1_RECT_F track = Rc(28, 176, 38, 20);
        fillRound(track, 10.0f, _settings.startWithWindows ? Hex(0x5865F2) : Hex(0x4E5058));
        const float cx = _settings.startWithWindows ? 56.0f : 38.0f;
        _brush->SetColor(Hex(0xFFFFFF));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, 186.0f), 7.0f, 7.0f), _brush.Get());

        // Show notifications toggle row.
        fillRound(kNotifRow, 8.0f, Hex(0x2B2D31));
        strokeRound(kNotifRow, 8.0f, Hex(0x313338));
        drawTxt(L"إظهار الإشعارات", Rc(72, 214, 320, 40), _bodyFmt.Get(), Hex(0xF2F3F5));

        const D2D1_RECT_F notifTrack = Rc(28, 224, 38, 20);
        fillRound(notifTrack, 10.0f, _settings.showNotifications ? Hex(0x5865F2) : Hex(0x4E5058));
        const float ncx = _settings.showNotifications ? 56.0f : 38.0f;
        _brush->SetColor(Hex(0xFFFFFF));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ncx, 234.0f), 7.0f, 7.0f), _brush.Get());
    } else if (_activeTab == 1) {
        drawTxt(L"اختصار الالتقاط", Rc(16, 94, 388, 22), _smallFmt.Get(), Hex(0x949BA4));
        fillRound(kHotkeyBox, 8.0f, Hex(0x2B2D31));
        strokeRound(kHotkeyBox, 8.0f, _listeningHotkey ? Hex(0x5865F2) : Hex(0x313338), 1.5f);
        const std::wstring isolatedHotkey = L"\u2066" + FormatHotkey(_settings.hotkeyModifiers, _settings.hotkeyVirtualKey) + L"\u2069";
        drawTxt(isolatedHotkey, kHotkeyBox, _centerFmt.Get(), Hex(0xF2F3F5));

        fillRound(kResetBtn, 8.0f, Hex(0x2B2D31));
        strokeRound(kResetBtn, 8.0f, Hex(0x313338));
        drawTxt(L"استعادة PrintScreen", kResetBtn, _centerFmt.Get(), Hex(0xF2F3F5));

        drawTxt(
            _listeningHotkey ? L"اضغط مفتاح الاختصار الآن (Esc للإلغاء)." : L"اضغط الحقل ثم اختر مفتاح الاختصار.",
            Rc(16, 168, 388, 24), _smallFmt.Get(), Hex(0x949BA4));
    } else if (_activeTab == 2) {
        drawTxt(L"صيغة الحفظ الافتراضية", Rc(16, 94, 388, 22), _smallFmt.Get(), Hex(0x949BA4));

        const bool isPng = _settings.defaultFormat != ImageFormat::Jpg;
        fillRound(kFmtPngCard, 8.0f, isPng ? Hex(0x272B40) : Hex(0x2B2D31));
        strokeRound(kFmtPngCard, 8.0f, isPng ? Hex(0x5865F2) : Hex(0x313338), 1.5f);
        drawTxt(L"PNG", Rc(kFmtPngCard.left, kFmtPngCard.top + 14, 189, 22), _centerFmt.Get(), Hex(0xF2F3F5));
        drawTxt(L"جودة كاملة", Rc(kFmtPngCard.left, kFmtPngCard.top + 38, 189, 20), _centerFmt.Get(), Hex(0x949BA4));

        fillRound(kFmtJpgCard, 8.0f, !isPng ? Hex(0x272B40) : Hex(0x2B2D31));
        strokeRound(kFmtJpgCard, 8.0f, !isPng ? Hex(0x5865F2) : Hex(0x313338), 1.5f);
        drawTxt(L"JPG", Rc(kFmtJpgCard.left, kFmtJpgCard.top + 14, 189, 22), _centerFmt.Get(), Hex(0xF2F3F5));
        drawTxt(L"حجم أصغر", Rc(kFmtJpgCard.left, kFmtJpgCard.top + 38, 189, 20), _centerFmt.Get(), Hex(0x949BA4));

        drawTxt(L"تُحفظ الصور خاليةً من بيانات EXIF.", Rc(16, 198, 388, 22), _smallFmt.Get(), Hex(0x949BA4));
    } else {
        // Tab 3: التحديث
        fillRound(kUpdateCard, 8.0f, Hex(0x2B2D31));
        strokeRound(kUpdateCard, 8.0f, Hex(0x313338));
        drawTxt(L"الإصدار " + _versionLabel, Rc(162, 114, 230, 24), _bodyFmt.Get(), Hex(0xF2F3F5));
        drawTxt(_updateStatus, Rc(162, 138, 230, 22), _smallFmt.Get(),
            _availableUpdate ? Hex(0x57F287) : Hex(0x949BA4));

        const bool hasUpdate = _availableUpdate.has_value();
        D2D1_COLOR_F btnBg = _updateBusy ? Hex(0x3A3D44) : (hasUpdate ? Hex(0x5865F2) : Hex(0x35373C));
        fillRound(kUpdateBtn, 8.0f, btnBg);
        const wchar_t* btnLabel = _updateBusy ? L"جارٍ العمل..." : (hasUpdate ? L"تحديث الآن" : L"التحقق من التحديثات");
        drawTxt(btnLabel, kUpdateBtn, _centerFmt.Get(), Hex(0xFFFFFF));

        // Auto-update on startup toggle row.
        fillRound(kAutoUpdateRow, 8.0f, Hex(0x2B2D31));
        strokeRound(kAutoUpdateRow, 8.0f, Hex(0x313338));
        drawTxt(L"التحديث التلقائي عند التشغيل", Rc(72, 180, 320, 40), _bodyFmt.Get(), Hex(0xF2F3F5));

        const D2D1_RECT_F autoTrack = Rc(28, 190, 38, 20);
        fillRound(autoTrack, 10.0f, _settings.autoUpdateOnStartup ? Hex(0x5865F2) : Hex(0x4E5058));
        const float acx = _settings.autoUpdateOnStartup ? 56.0f : 38.0f;
        _brush->SetColor(Hex(0xFFFFFF));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(acx, 200.0f), 7.0f, 7.0f), _brush.Get());

        drawTxt(L"تُجلب التحديثات من GitHub فقط مع التحقق من SHA-256.", Rc(16, 232, 388, 22), _smallFmt.Get(), Hex(0x949BA4));
    }

    // Footer divider & buttons.
    _brush->SetColor(Hex(0x313338));
    _rt->DrawLine(D2D1::Point2F(0, 276), D2D1::Point2F(kWinW, 276), _brush.Get(), 1.0f);

    fillRound(kCancelBtn, 8.0f, Hex(0x2B2D31));
    strokeRound(kCancelBtn, 8.0f, Hex(0x313338));
    drawTxt(L"إلغاء", kCancelBtn, _centerFmt.Get(), Hex(0xF2F3F5));

    fillRound(kSaveBtn, 8.0f, Hex(0x5865F2));
    drawTxt(L"حفظ", kSaveBtn, _centerFmt.Get(), Hex(0xFFFFFF));

    if (_rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
    }
}

void SettingsWindow::OnLButtonDown(int x, int y) {
    if (Contains(kCloseBtn, x, y) || Contains(kCancelBtn, x, y)) {
        CloseDialog();
        return;
    }
    if (Contains(kSaveBtn, x, y)) {
        CommitSave();
        return;
    }
    if (Contains(kTab0, x, y)) {
        _activeTab = 0; SetListeningHotkey(false); UpdateChildControls(); InvalidateRect(_hwnd, nullptr, FALSE); return;
    }
    if (Contains(kTab1, x, y)) {
        _activeTab = 1; UpdateChildControls(); InvalidateRect(_hwnd, nullptr, FALSE); return;
    }
    if (Contains(kTab2, x, y)) {
        _activeTab = 2; SetListeningHotkey(false); UpdateChildControls(); InvalidateRect(_hwnd, nullptr, FALSE); return;
    }
    if (Contains(kTab3, x, y)) {
        _activeTab = 3; SetListeningHotkey(false); UpdateChildControls(); InvalidateRect(_hwnd, nullptr, FALSE); return;
    }

    if (_activeTab == 0) {
        if (Contains(kBrowseBtn, x, y)) {
            BrowseFolder();
        } else if (Contains(kStartupRow, x, y)) {
            _settings.startWithWindows = !_settings.startWithWindows;
            InvalidateRect(_hwnd, nullptr, FALSE);
        } else if (Contains(kNotifRow, x, y)) {
            _settings.showNotifications = !_settings.showNotifications;
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
    } else if (_activeTab == 1) {
        if (Contains(kHotkeyBox, x, y)) {
            SetListeningHotkey(true);
            SetFocus(_hwnd);
            InvalidateRect(_hwnd, nullptr, FALSE);
        } else if (Contains(kResetBtn, x, y)) {
            _settings.hotkeyModifiers = 0;
            _settings.hotkeyVirtualKey = VK_SNAPSHOT;
            SetListeningHotkey(false);
            InvalidateRect(_hwnd, nullptr, FALSE);
        } else {
            SetListeningHotkey(false);
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
    } else if (_activeTab == 2) {
        if (Contains(kFmtPngCard, x, y)) {
            _settings.defaultFormat = ImageFormat::Png;
            InvalidateRect(_hwnd, nullptr, FALSE);
        } else if (Contains(kFmtJpgCard, x, y)) {
            _settings.defaultFormat = ImageFormat::Jpg;
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
    } else {
        if (Contains(kUpdateBtn, x, y)) {
            TriggerUpdateButton();
        } else if (Contains(kAutoUpdateRow, x, y)) {
            _settings.autoUpdateOnStartup = !_settings.autoUpdateOnStartup;
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
    }
}

void SettingsWindow::OnMouseMove(int x, int y) {
    int hover = -1;
    if (Contains(kCloseBtn, x, y)) hover = 0;
    else if (_activeTab == 0 && Contains(kBrowseBtn, x, y)) hover = 1;
    if (hover != _hoverId) {
        _hoverId = hover;
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void SettingsWindow::OnKeyDown(WPARAM vk) {
    if (_listeningHotkey) {
        if (vk == VK_ESCAPE) {
            SetListeningHotkey(false);
            InvalidateRect(_hwnd, nullptr, FALSE);
            return;
        }
        if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) {
            return;
        }
        uint32_t mods = 0;
        if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
        if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
        if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
        _settings.hotkeyModifiers = mods;
        _settings.hotkeyVirtualKey = static_cast<uint32_t>(vk);
        SetListeningHotkey(false);
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (vk == VK_ESCAPE) {
        CloseDialog();
    } else if (vk == VK_RETURN) {
        CommitSave();
    }
}

void SettingsWindow::BrowseFolder() {
    if (_modalDialogOpen) {
        return;
    }
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        return;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"اختر مجلد الحفظ الافتراضي");

    std::shared_ptr<AliveState> alive = _aliveState;
    _modalDialogOpen = true;
    const HRESULT showHr = dlg->Show(_hwnd);
    {
        std::lock_guard<std::mutex> lock(alive->mtx);
        if (!alive->alive) {
            return;
        }
    }
    _modalDialogOpen = false;

    if (SUCCEEDED(showHr)) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR raw = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) && raw) {
                _settings.saveDirectory = raw;
                CoTaskMemFree(raw);
                if (_saveDirEdit) {
                    SetWindowTextW(_saveDirEdit, _settings.saveDirectory.c_str());
                }
            }
        }
    }
}

void SettingsWindow::TriggerUpdateButton() {
    if (_updateBusy) return;
    _updateBusy = true;

    std::shared_ptr<AliveState> aliveState = _aliveState;
    if (_availableUpdate && _onInstallUpdate) {
        const UpdateReleaseInfo rel = *_availableUpdate;
        _updateStatus = L"جارٍ تنزيل التحديث...";
        InvalidateRect(_hwnd, nullptr, FALSE);

        auto installFn = _onInstallUpdate;
        std::thread([aliveState, rel, installFn]() {
            std::wstring err;
            auto prog = [aliveState](int pct) {
                std::lock_guard<std::mutex> lock(aliveState->mtx);
                if (aliveState->alive && aliveState->hwnd && IsWindow(aliveState->hwnd)) {
                    PostMessageW(aliveState->hwnd, MsgUpdateProgress, static_cast<WPARAM>(pct), 0);
                }
            };
            const bool ok = installFn(rel, prog, err);
            auto* heapErr = new std::wstring(std::move(err));
            std::lock_guard<std::mutex> lock(aliveState->mtx);
            if (aliveState->alive && aliveState->hwnd && IsWindow(aliveState->hwnd)) {
                if (!PostMessageW(aliveState->hwnd, MsgUpdateInstallDone, ok ? 1 : 0, reinterpret_cast<LPARAM>(heapErr))) {
                    delete heapErr;
                }
            } else {
                delete heapErr;
            }
        }).detach();
    } else if (_onCheckUpdate) {
        _updateStatus = L"جارٍ التحقق من التحديثات...";
        InvalidateRect(_hwnd, nullptr, FALSE);

        auto checkFn = _onCheckUpdate;
        std::thread([aliveState, checkFn]() {
            auto* res = new UpdateCheckResult(checkFn());
            std::lock_guard<std::mutex> lock(aliveState->mtx);
            if (aliveState->alive && aliveState->hwnd && IsWindow(aliveState->hwnd)) {
                if (!PostMessageW(aliveState->hwnd, MsgUpdateCheckDone, 0, reinterpret_cast<LPARAM>(res))) {
                    delete res;
                }
            } else {
                delete res;
            }
        }).detach();
    } else {
        _updateBusy = false;
    }
}

void SettingsWindow::CommitSave() {
    SetListeningHotkey(false);
    if (_saveDirEdit) {
        const int len = GetWindowTextLengthW(_saveDirEdit);
        std::wstring dir;
        if (len > 0) {
            dir.resize(static_cast<size_t>(len));
            GetWindowTextW(_saveDirEdit, dir.data(), len + 1);
        }
        while (!dir.empty() && (dir.front() == L' ' || dir.front() == L'\t')) dir.erase(dir.begin());
        while (!dir.empty() && (dir.back() == L' ' || dir.back() == L'\t')) dir.pop_back();
        _settings.saveDirectory = dir.empty() ? AppSettings::CreateDefault().saveDirectory : std::move(dir);
    }
    if (_onSaved) {
        _onSaved(_settings);
    }
    CloseDialog();
}

void SettingsWindow::CloseDialog() {
    if (_hwnd) {
        DestroyWindow(_hwnd);
    }
}

std::wstring SettingsWindow::FormatHotkey(uint32_t mods, uint32_t vk) {
    std::wstring s;
    if (mods & MOD_CONTROL) s += L"Ctrl + ";
    if (mods & MOD_ALT) s += L"Alt + ";
    if (mods & MOD_SHIFT) s += L"Shift + ";
    if (mods & MOD_WIN) s += L"Win + ";

    if (vk == VK_SNAPSHOT) return s + L"PrintScreen";
    if (vk == VK_DELETE) return s + L"Delete";
    if (vk == VK_INSERT) return s + L"Insert";
    if (vk == VK_HOME) return s + L"Home";
    if (vk == VK_END) return s + L"End";
    if (vk == VK_PRIOR) return s + L"PageUp";
    if (vk == VK_NEXT) return s + L"PageDown";
    if (vk == VK_LEFT) return s + L"Left";
    if (vk == VK_RIGHT) return s + L"Right";
    if (vk == VK_UP) return s + L"Up";
    if (vk == VK_DOWN) return s + L"Down";
    if (vk == VK_PAUSE) return s + L"Pause";
    if (vk == VK_SCROLL) return s + L"ScrollLock";
    if (vk == VK_SPACE) return s + L"Space";
    if (vk == VK_TAB) return s + L"Tab";
    if (vk == VK_BACK) return s + L"Backspace";
    if (vk >= '0' && vk <= '9') return s + wchar_t(vk);
    if (vk >= 'A' && vk <= 'Z') return s + wchar_t(vk);
    if (vk >= VK_F1 && vk <= VK_F24) return s + L"F" + std::to_wstring(vk - VK_F1 + 1);

    wchar_t name[64]{};
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 64) > 0) {
        return s + name;
    }
    return s + L"Key " + std::to_wstring(vk);
}

} // namespace swiftshot
