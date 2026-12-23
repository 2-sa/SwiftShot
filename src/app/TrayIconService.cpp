#include "app/TrayIconService.hpp"

#include <cstring>

namespace snapzero {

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
    wcscpy_s(nid.szTip, L"SnapZero (Offline)");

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
    wcscpy_s(nid.szTip, L"SnapZero (Offline)");
    _added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    return _added;
}

void TrayIconService::Destroy() {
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

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    AppendMenuW(menu, MF_STRING, CmdCapture, L"التقاط");
    AppendMenuW(menu, MF_STRING, CmdCaptureFullScreen, L"التقاط الشاشة كاملة");
    AppendMenuW(menu, MF_STRING, CmdSettings, L"الإعدادات");

    std::wstring updateLabel;
    UINT updateFlags = MF_STRING;
    if (_updateBusy) {
        updateLabel = _busyLabel.empty() ? L"جارٍ التحديث..." : _busyLabel;
        updateFlags |= MF_GRAYED;
    } else if (!_availableTag.empty()) {
        updateLabel = L"تحديث إلى " + _availableTag;
    } else {
        updateLabel = L"التحقق من التحديثات";
    }
    AppendMenuW(menu, updateFlags, CmdUpdate, updateLabel.c_str());
    if (!_availableTag.empty() && !_updateBusy) {
        SetMenuDefaultItem(menu, CmdUpdate, FALSE);
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CmdExit, L"خروج");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(_hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LAYOUTRTL, pt.x, pt.y, 0, _hwnd, nullptr);
    PostMessageW(_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void TrayIconService::ShowNotification(const std::wstring& title, const std::wstring& message) {
    if (!_added || !_hwnd) {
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
    if (!_added || !_hwnd) {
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

} // namespace snapzero
