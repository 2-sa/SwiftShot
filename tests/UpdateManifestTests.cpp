#include "TestRunner.hpp"

#include "core/UpdateManifest.hpp"

using snapzero::GitHubReleaseParser;
using snapzero::SemVer;
using snapzero::UpdateReleaseInfo;

SNAPZERO_TEST(SemVer_TreatsFourPartVersionAsEqualToThreePartTag) {
    SemVer current{};
    SemVer same{};
    SemVer newer{};
    ASSERT_TRUE(SemVer::TryParse("0.5.0.0", current));
    ASSERT_TRUE(SemVer::TryParse("v0.5.0", same));
    ASSERT_TRUE(SemVer::TryParse("v0.5.1", newer));
    ASSERT_FALSE(GitHubReleaseParser::IsUpdateAvailable(current, same));
    ASSERT_TRUE(GitHubReleaseParser::IsUpdateAvailable(current, newer));
}

SNAPZERO_TEST(TryParseLatestRelease_IgnoresDraftAndPrerelease) {
    UpdateReleaseInfo info;
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v2.0.0","draft":true,"prerelease":false,"assets":[]})", info));
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v2.0.0","draft":false,"prerelease":true,"assets":[]})", info));
}

SNAPZERO_TEST(IsAllowedGitHubHost_AllowsOnlyHttpsGitHubHosts) {
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://api.github.com/repos/2-sa/SnapZero/releases/latest"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com/2-sa/SnapZero/releases/download/v1.0.0/SnapZero-Setup.exe"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://objects.githubusercontent.com/abc"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://release-assets.githubusercontent.com/xyz"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("http://github.com/2-sa/SnapZero"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://evil.example/SnapZero-Setup.exe"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com.evil.example/file"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com:8443/2-sa/SnapZero"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com:443/2-sa/SnapZero"));
}

SNAPZERO_TEST(TryParseLatestRelease_FiltersUnsafeAssetUrls) {
    const char* json = R"({
        "tag_name": "v1.2.3",
        "draft": false,
        "prerelease": false,
        "html_url": "https://github.com/2-sa/SnapZero/releases/tag/v1.2.3",
        "assets": [
            {"name": "SnapZero-Setup.exe", "size": 123456, "browser_download_url": "https://github.com/2-sa/SnapZero/releases/download/v1.2.3/SnapZero-Setup.exe"},
            {"name": "Evil.exe", "size": 999, "browser_download_url": "https://evil.example/Evil.exe"},
            {"name": "Plain.exe", "size": 999, "browser_download_url": "http://github.com/2-sa/SnapZero/Plain.exe"}
        ]
    })";
    UpdateReleaseInfo info;
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(json, info));
    ASSERT_EQ(info.tagName, std::string("v1.2.3"));
    ASSERT_EQ(info.version.major, 1);
    ASSERT_EQ(info.version.minor, 2);
    ASSERT_EQ(info.version.patch, 3);
    ASSERT_EQ(info.assets.size(), static_cast<size_t>(1));
    ASSERT_EQ(info.assets[0].name, std::string("SnapZero-Setup.exe"));
}

SNAPZERO_TEST(TryFindExpectedSha256_HandlesCrlfUppercaseAndMissing) {
    const std::string sums =
        "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF  SnapZero-Setup.exe\r\n"
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210  SnapZero.exe\n";
    std::string found;
    ASSERT_TRUE(GitHubReleaseParser::TryFindExpectedSha256(sums, "SnapZero-Setup.exe", found));
    ASSERT_EQ(found, std::string("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    ASSERT_FALSE(GitHubReleaseParser::TryFindExpectedSha256(sums, "Missing.exe", found));
    ASSERT_FALSE(GitHubReleaseParser::TryFindExpectedSha256("short  SnapZero-Setup.exe\n", "SnapZero-Setup.exe", found));
}
