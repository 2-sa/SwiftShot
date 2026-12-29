#pragma once

#include "core/UpdateManifest.hpp"
#include "macos/SettingsWindowMac.hpp"

#include <filesystem>
#include <functional>
#include <string>

namespace swiftshot {

class UpdateServiceMac {
public:
    static constexpr const char* LatestReleaseApiUrl =
        "https://api.github.com/repos/2-sa/SwiftShot/releases/latest";
    static constexpr const char* DmgAssetName = "SwiftShot-macOS-arm64.dmg";
    static constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";

    UpdateServiceMac();

    const SemVer& CurrentVersion() const noexcept { return _currentVersion; }
    std::string CurrentVersionLabelUtf8() const;

    // Async HTTPS check against GitHub Releases API (completion invoked on main queue).
    void CheckForUpdateAsync(std::function<void(UpdateCheckResultMac)> completion) const;

    // Async download, fail-closed SHA-256 verification, and atomic .app swap (or DMG fallback).
    // onProgress (0..100) and onDone(willRelaunch, messageUtf8) invoked on main queue.
    void DownloadVerifyAndInstallAsync(
        const UpdateReleaseInfo& release,
        std::function<void(int)> onProgress,
        std::function<void(bool willRelaunch, std::string messageUtf8)> onDone) const;

    static bool VerifyFileSha256(
        const std::filesystem::path& filePath,
        const std::string& expectedShaHexLower);

private:
    SemVer _currentVersion{};
};

} // namespace swiftshot
