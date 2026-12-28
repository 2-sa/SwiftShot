#pragma once

#include "core/UpdateManifest.hpp"

#include <functional>
#include <optional>
#include <string>

namespace swiftshot {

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
    static constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";

    UpdateService();

    const SemVer& CurrentVersion() const noexcept { return _currentVersion; }
    std::wstring CurrentVersionLabel() const;

    UpdateCheckResult CheckForUpdate() const;
    bool DownloadAndVerifyInstaller(
        const UpdateReleaseInfo& release,
        const std::function<void(int)>& onProgress,
        std::wstring& outInstallerPath,
        std::string& outVerifiedSha256,
        std::wstring& outError) const;
    static bool VerifyFileSha256(const std::wstring& filePath, const std::string& expectedShaHexLower);
    bool LaunchInstaller(const std::wstring& installerPath, bool silent = false) const;

private:
    SemVer _currentVersion{};
};

} // namespace swiftshot
