#pragma once

#include "app/UpdateService.hpp"
#include "core/Settings.hpp"

#include <Windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace swiftshot {

class SettingsWindow {
public:
    static constexpr UINT MsgUpdateCheckDone = WM_APP + 50;
    static constexpr UINT MsgUpdateProgress = WM_APP + 51;
    static constexpr UINT MsgUpdateInstallDone = WM_APP + 52;

    struct AliveState {
        std::mutex mtx;
        HWND hwnd = nullptr;
        bool alive = true;
    };

    SettingsWindow(
        const AppSettings& currentSettings,
        std::wstring currentVersionLabel,
        std::optional<UpdateReleaseInfo> initialAvailableUpdate,
        std::function<UpdateCheckResult()> onCheckUpdate,
        std::function<bool(const UpdateReleaseInfo&, const std::function<void(int)>&, std::wstring&)> onInstallUpdate,
        std::function<void(bool)> onHotkeyListeningChanged,
        std::function<void(const AppSettings&)> onSaved,
        std::function<void()> onClosed);
    ~SettingsWindow();

    bool Show(HWND owner = nullptr);
    void FocusIfOpen();
    bool IsOpen() const noexcept { return _hwnd != nullptr; }

    static std::wstring FormatHotkey(uint32_t mods, uint32_t vk);

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool CreateDeviceResources();
    void DiscardDeviceResources();
    void Render();
    void UpdateChildControls();
    void SetListeningHotkey(bool listening);
    void ApplyDpiScale(UINT dpi);
    void OnLButtonDown(int x, int y);
    void OnMouseMove(int x, int y);
    void OnKeyDown(WPARAM vk);
    void BrowseFolder();
    void TriggerUpdateButton();
    void CommitSave();
    void CloseDialog();

    AppSettings _settings{};
    std::wstring _versionLabel;
    std::optional<UpdateReleaseInfo> _availableUpdate;
    std::function<UpdateCheckResult()> _onCheckUpdate;
    std::function<bool(const UpdateReleaseInfo&, const std::function<void(int)>&, std::wstring&)> _onInstallUpdate;
    std::function<void(bool)> _onHotkeyListeningChanged;
    std::function<void(const AppSettings&)> _onSaved;
    std::function<void()> _onClosed;

    HWND _hwnd = nullptr;
    HWND _saveDirEdit = nullptr;
    HFONT _editFont = nullptr;
    HBRUSH _editBgBrush = nullptr;
    float _dpiScale = 1.0f;
    bool _destroying = false;

    Microsoft::WRL::ComPtr<ID2D1Factory> _d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> _dwriteFactory;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> _rt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _brush;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _titleFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _bodyFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _smallFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _centerFmt;

    int _activeTab = 0; // 0: عام, 1: الاختصارات, 2: الصيغة, 3: التحديث
    bool _listeningHotkey = false;
    bool _modalDialogOpen = false;
    bool _updateBusy = false;
    std::wstring _updateStatus;
    std::shared_ptr<AliveState> _aliveState;
    int _hoverId = -1;
    bool _trackingMouseLeave = false;
};

} // namespace swiftshot
