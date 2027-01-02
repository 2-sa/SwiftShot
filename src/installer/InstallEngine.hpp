#pragma once

#include <functional>
#include <string>

namespace swiftshot::installer {

struct InstallResult {
    bool success = false;
    std::wstring stepLabel;
    std::wstring errorDetail;
    std::wstring installedExePath;
};

class InstallEngine {
public:
    using ProgressFn = std::function<void(int percent, const std::wstring& status)>;

    static std::wstring DefaultInstallDirectory();
    static InstallResult Install(const ProgressFn& progress);
    static InstallResult Uninstall(const ProgressFn& progress, bool deferSelfCleanup = false);
    static void ScheduleUninstallSelfCleanup();
    static bool LaunchInstalledApp(const std::wstring& exePath);
};

} // namespace swiftshot::installer
