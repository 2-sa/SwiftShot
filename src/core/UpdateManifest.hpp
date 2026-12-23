#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace swiftshot {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;

    static bool TryParse(std::string_view text, SemVer& out) noexcept;
    int Compare(const SemVer& other) const noexcept;
    std::string ToTagString() const;
    bool operator==(const SemVer& other) const noexcept;
};

struct ReleaseAssetInfo {
    std::string name;
    std::string downloadUrl;
    uint64_t sizeBytes = 0;
};

struct UpdateReleaseInfo {
    std::string tagName;
    SemVer version;
    std::string htmlUrl;
    std::vector<ReleaseAssetInfo> assets;
};

class GitHubReleaseParser {
public:
    static bool IsUpdateAvailable(const SemVer& current, const SemVer& candidate) noexcept;
    static bool IsAllowedGitHubHost(std::string_view url) noexcept;
    static bool TryParseLatestRelease(std::string_view json, UpdateReleaseInfo& out);
    static bool TryFindExpectedSha256(
        std::string_view checksums,
        std::string_view assetName,
        std::string& outHexLower);
};

} // namespace swiftshot
