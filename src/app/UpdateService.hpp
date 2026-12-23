#pragma once

#include "core/UpdateManifest.hpp"

#include <functional>
#include <optional>
#include <string>

namespace snapzero {

enum class UpdateCheckStatus {
    UpToDate,
    UpdateAvailable,
    Error,
};

struct UpdateCheckResult {
    UpdateCheckStatus status = UpdateCheckStatus::Error;
    std::optional<UpdateReleaseInfo> release;
    std::wstring errorMessage;
};

class UpdateService {
public:
    static constexpr const char* LatestReleaseApiUrl =
        "https://api.github.com/repos/2-sa/SwiftShot/releases/latest";
    static constexpr const char* InstallerAssetName = "SwiftShot-Setup.exe";
    static constexpr const char* LegacyInstallerAssetName = "SnapZero-Setup.exe";
    static constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";

    UpdateService();

    const SemVer& CurrentVersion() const noexcept { return _currentVersion; }
    std::wstring CurrentVersionLabel() const;

    UpdateCheckResult CheckForUpdate() const;
    bool DownloadAndVerifyInstaller(
        const UpdateReleaseInfo& release,
        const std::function<void(int)>& onProgress,
        std::wstring& outInstallerPath,
        std::wstring& outError) const;
    bool LaunchInstaller(const std::wstring& installerPath) const;

private:
    SemVer _currentVersion{};
};

} // namespace snapzero
