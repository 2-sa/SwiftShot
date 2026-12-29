#pragma once

#include "core/Settings.hpp"
#include "core/UpdateManifest.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace swiftshot {

enum class UpdateCheckStatusMac {
    UpToDate,
    UpdateAvailable,
    Error,
};

struct UpdateCheckResultMac {
    UpdateCheckStatusMac status = UpdateCheckStatusMac::Error;
    std::optional<UpdateReleaseInfo> release;
    std::string errorMessageUtf8;
};

class SettingsWindowMac {
public:
    SettingsWindowMac(
        const AppSettings& currentSettings,
        std::string currentVersionLabelUtf8,
        std::optional<UpdateReleaseInfo> initialAvailableUpdate,
        std::function<void(std::function<void(UpdateCheckResultMac)>)> onCheckUpdateAsync,
        std::function<void(const UpdateReleaseInfo&,
                           std::function<void(int)>,
                           std::function<void(bool, std::string)>)> onInstallUpdateAsync,
        std::function<void(bool)> onHotkeyListeningChanged,
        std::function<void(const AppSettings&)> onSaved,
        std::function<void()> onClosed);
    ~SettingsWindowMac();

    SettingsWindowMac(const SettingsWindowMac&) = delete;
    SettingsWindowMac& operator=(const SettingsWindowMac&) = delete;

    void Show();
    void FocusIfOpen();
    void SetAvailableUpdate(std::optional<UpdateReleaseInfo> release);
    bool IsOpen() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace swiftshot
