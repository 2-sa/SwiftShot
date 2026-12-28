#include "TestRunner.hpp"

#include "core/UpdateManifest.hpp"

using swiftshot::GitHubReleaseParser;
using swiftshot::SemVer;
using swiftshot::UpdateReleaseInfo;

SWIFTSHOT_TEST(SemVer_TreatsFourPartVersionAsEqualToThreePartTag) {
    SemVer current{};
    SemVer same{};
    SemVer newer{};
    ASSERT_TRUE(SemVer::TryParse("0.5.0.0", current));
    ASSERT_TRUE(SemVer::TryParse("v0.5.0", same));
    ASSERT_TRUE(SemVer::TryParse("v0.5.1", newer));
    ASSERT_FALSE(GitHubReleaseParser::IsUpdateAvailable(current, same));
    ASSERT_TRUE(GitHubReleaseParser::IsUpdateAvailable(current, newer));
}

SWIFTSHOT_TEST(TryParseLatestRelease_IgnoresDraftAndPrerelease) {
    UpdateReleaseInfo info;
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v2.0.0","draft":true,"prerelease":false,"assets":[]})", info));
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v2.0.0","draft":false,"prerelease":true,"assets":[]})", info));
}

SWIFTSHOT_TEST(IsAllowedGitHubHost_AllowsOnlyHttpsGitHubHosts) {
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://api.github.com/repos/2-sa/SwiftShot/releases/latest"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com/2-sa/SwiftShot/releases/download/v1.0.0/SwiftShot-Setup.exe"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://objects.githubusercontent.com/abc"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://release-assets.githubusercontent.com/xyz"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("http://github.com/2-sa/SwiftShot"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://evil.example/SwiftShot-Setup.exe"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com.evil.example/file"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com:8443/2-sa/SwiftShot"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://api.github.com@evil.example/file"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com\\@evil.example/file"));
    ASSERT_FALSE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com /file"));
    ASSERT_TRUE(GitHubReleaseParser::IsAllowedGitHubHost("https://github.com:443/2-sa/SwiftShot"));
}

SWIFTSHOT_TEST(TryParseLatestRelease_FiltersUnsafeAssetUrls) {
    const char* json = R"({
        "tag_name": "v1.2.3",
        "draft": false,
        "prerelease": false,
        "html_url": "https://github.com/2-sa/SwiftShot/releases/tag/v1.2.3",
        "assets": [
            {"name": "SwiftShot-Setup.exe", "size": 123456, "browser_download_url": "https://github.com/2-sa/SwiftShot/releases/download/v1.2.3/SwiftShot-Setup.exe"},
            {"name": "Evil.exe", "size": 999, "browser_download_url": "https://evil.example/Evil.exe"},
            {"name": "Plain.exe", "size": 999, "browser_download_url": "http://github.com/2-sa/SwiftShot/Plain.exe"}
        ]
    })";
    UpdateReleaseInfo info;
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(json, info));
    ASSERT_EQ(info.tagName, std::string("v1.2.3"));
    ASSERT_EQ(info.version.major, 1);
    ASSERT_EQ(info.version.minor, 2);
    ASSERT_EQ(info.version.patch, 3);
    ASSERT_EQ(info.assets.size(), static_cast<size_t>(1));
    ASSERT_EQ(info.assets[0].name, std::string("SwiftShot-Setup.exe"));
}

SWIFTSHOT_TEST(TryFindExpectedSha256_HandlesCrlfUppercaseAndMissing) {
    const std::string sums =
        "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF  SwiftShot-Setup.exe\r\n"
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210  SwiftShot.exe\n";
    std::string found;
    ASSERT_TRUE(GitHubReleaseParser::TryFindExpectedSha256(sums, "SwiftShot-Setup.exe", found));
    ASSERT_EQ(found, std::string("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    ASSERT_FALSE(GitHubReleaseParser::TryFindExpectedSha256(sums, "Missing.exe", found));
    ASSERT_FALSE(GitHubReleaseParser::TryFindExpectedSha256("short  SwiftShot-Setup.exe\n", "SwiftShot-Setup.exe", found));

    // Binary mode '*' prefix must also match.
    const std::string binarySums =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef *SwiftShot-Setup.exe\n";
    ASSERT_TRUE(GitHubReleaseParser::TryFindExpectedSha256(binarySums, "SwiftShot-Setup.exe", found));
    ASSERT_EQ(found, std::string("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
}

SWIFTSHOT_TEST(SemVer_RejectsExcessiveDotsWithoutAllocating) {
    SemVer ver{};
    ASSERT_FALSE(SemVer::TryParse(std::string(5000, '.'), ver));
    ASSERT_FALSE(SemVer::TryParse("1.2.3.4.5", ver));
}

SWIFTSHOT_TEST(TryParseLatestRelease_RejectsControlCharsAndValidatesUnicodeEscapes) {
    UpdateReleaseInfo info;
    std::string withCtrl = R"({"tag_name":"v1.2.3","draft":false,"prerelease":false,"assets":[]})";
    withCtrl.insert(withCtrl.find("v1.2.3") + 1, 1, '\x01');
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(withCtrl, info));

    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.\uZZZZ","draft":false,"prerelease":false,"assets":[]})", info));

    const char* validEsc = R"({
        "tag_name": "v1.2.4",
        "draft": false,
        "prerelease": false,
        "assets": [
            {"name": "SwiftShot-Setup.exe", "size": 100, "browser_download_url": "https://github.com/2-sa/SwiftShot/releases/download/v1.2.4/SwiftShot-Setup.exe?a=1\u0026b=2"}
        ]
    })";
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(validEsc, info));
    ASSERT_EQ(info.assets.size(), static_cast<size_t>(1));
    ASSERT_TRUE(info.assets[0].downloadUrl.find("a=1&b=2") != std::string::npos);
}
