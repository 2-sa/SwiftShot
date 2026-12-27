#pragma once

#include <Windows.h>
#include <shellapi.h>

#include <string>

namespace swiftshot {

class TrayIconService {
public:
    static constexpr UINT CallbackMessage = WM_APP + 10;
    static constexpr UINT CmdCapture = 1001;
    static constexpr UINT CmdCaptureFullScreen = 1005;
    static constexpr UINT CmdSettings = 1002;
    static constexpr UINT CmdUpdate = 1003;
    static constexpr UINT CmdExit = 1004;

    ~TrayIconService();

    bool Create(HWND hwnd, HICON icon);
    bool Recreate();
    void Destroy();

    void ShowMenu();
    void CloseMenu();
    void SetTooltip(const std::wstring& tooltip);
    void SetNotificationsEnabled(bool enabled) noexcept { _notificationsEnabled = enabled; }
    void ShowNotification(const std::wstring& title, const std::wstring& message);
    void ShowUpdateNotification(const std::wstring& title, const std::wstring& message);

    void SetAvailableUpdate(const std::wstring& tagName);
    void SetUpdateBusy(bool isBusy, const std::wstring& label = {});

    bool IsAdded() const noexcept { return _added; }
    bool IsUpdateBalloonActive() const noexcept { return _updateBalloonActive; }
    void ClearUpdateBalloonActive() noexcept { _updateBalloonActive = false; }

private:
    HWND _hwnd = nullptr;
    HWND _menuHwnd = nullptr;
    HICON _icon = nullptr;
    bool _added = false;
    bool _updateBalloonActive = false;
    bool _updateBusy = false;
    bool _notificationsEnabled = true;
    std::wstring _tooltip = L"SwiftShot";
    std::wstring _availableTag;
    std::wstring _busyLabel;
};

} // namespace swiftshot
