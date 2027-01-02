#include "TestRunner.hpp"

#include "core/UpdateManifest.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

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

namespace {

std::string MakeRealisticReleaseJson(int assetCount) {
    std::string json;
    json.reserve(static_cast<size_t>(assetCount) * 1600 + 8192);
    json += "{\n";
    json += "  \"url\": \"https://api.github.com/repos/2-sa/SwiftShot/releases/12345678\",\n";
    json += "  \"html_url\": \"https://github.com/2-sa/SwiftShot/releases/tag/v1.1.15\",\n";
    json += "  \"id\": 12345678,\n";
    json += "  \"tag_name\": \"v1.1.15\",\n";
    json += "  \"target_commitish\": \"main\",\n";
    json += "  \"name\": \"SwiftShot v1.1.15\",\n";
    json += "  \"draft\": false,\n";
    json += "  \"prerelease\": false,\n";
    json += "  \"body\": \"";
    for (int i = 0; i < 60; ++i) {
        json += "Release notes line " + std::to_string(i) + " with performance improvements and fixes.\\n";
    }
    json += "\",\n";
    json += "  \"assets\": [\n";
    for (int i = 0; i < assetCount; ++i) {
        if (i > 0) json += ",\n";
        const std::string assetName = (i == assetCount - 2)
            ? "SwiftShot-Setup.exe"
            : (i == assetCount - 1)
                ? "SHA256SUMS.txt"
                : ("asset-" + std::to_string(i) + "-windows-x64.bin");
        json += "    {\n";
        json += "      \"url\": \"https://api.github.com/repos/2-sa/SwiftShot/releases/assets/" + std::to_string(10000 + i) + "\",\n";
        json += "      \"id\": " + std::to_string(10000 + i) + ",\n";
        json += "      \"node_id\": \"RA_kwDOABCDEF1234567890" + std::to_string(i) + "\",\n";
        json += "      \"name\": \"" + assetName + "\",\n";
        json += "      \"label\": \"\",\n";
        json += "      \"uploader\": {\n";
        json += "        \"login\": \"github-actions[bot]\",\n";
        json += "        \"id\": 41898282,\n";
        json += "        \"node_id\": \"MDM6Qm90NDE4OTgyODI=\",\n";
        json += "        \"avatar_url\": \"https://avatars.githubusercontent.com/in/15368?v=4\",\n";
        json += "        \"gravatar_id\": \"\",\n";
        json += "        \"url\": \"https://api.github.com/users/github-actions%5Bbot%5D\",\n";
        json += "        \"html_url\": \"https://github.com/apps/github-actions\",\n";
        json += "        \"followers_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/followers\",\n";
        json += "        \"following_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/following{/other_user}\",\n";
        json += "        \"gists_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/gists{/gist_id}\",\n";
        json += "        \"starred_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/starred{/owner}{/repo}\",\n";
        json += "        \"subscriptions_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/subscriptions\",\n";
        json += "        \"organizations_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/orgs\",\n";
        json += "        \"repos_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/repos\",\n";
        json += "        \"type\": \"Bot\",\n";
        json += "        \"site_admin\": false\n";
        json += "      },\n";
        json += "      \"content_type\": \"application/octet-stream\",\n";
        json += "      \"state\": \"uploaded\",\n";
        json += "      \"size\": " + std::to_string(280000 + i * 17) + ",\n";
        json += "      \"download_count\": " + std::to_string(42 + i) + ",\n";
        json += "      \"created_at\": \"2026-01-01T00:00:00Z\",\n";
        json += "      \"updated_at\": \"2026-01-01T00:00:00Z\",\n";
        json += "      \"browser_download_url\": \"https://github.com/2-sa/SwiftShot/releases/download/v1.1.15/" + assetName + "\"\n";
        json += "    }";
    }
    json += "\n  ]\n}\n";
    return json;
}

std::string MakeAdversarialArrayJson(const char* elem, size_t targetBytes) {
    std::string s;
    s.reserve(targetBytes + 16);
    s.push_back('[');
    const size_t elemLen = std::strlen(elem);
    bool first = true;
    while (s.size() + elemLen + 2 < targetBytes) {
        if (!first) s.push_back(',');
        first = false;
        s.append(elem, elemLen);
    }
    s.push_back(']');
    return s;
}

double MedianMs(std::vector<double>& samples) {
    if (samples.empty()) return 0.0;
    std::sort(samples.begin(), samples.end());
    const size_t n = samples.size();
    return (n % 2 == 1) ? samples[n / 2] : 0.5 * (samples[n / 2 - 1] + samples[n / 2]);
}

} // namespace

SWIFTSHOT_TEST(TryParseLatestRelease_DuplicateKeysLastValueWins) {
    UpdateReleaseInfo info;
    // draft: false then draft: true -> rejected
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.2.3","draft":false,"draft":true,"prerelease":false,"assets":[]})", info));
    // draft: true then draft: false -> accepted
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.2.3","draft":true,"draft":false,"prerelease":false,"assets":[]})", info));
    ASSERT_EQ(info.tagName, std::string("v1.2.3"));
    // prerelease: true then prerelease: false -> accepted
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.2.3","draft":false,"prerelease":true,"prerelease":false,"assets":[]})", info));
    // duplicate tag_name -> last wins
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.0.0","tag_name":"v2.3.4","draft":false,"prerelease":false,"assets":[]})", info));
    ASSERT_EQ(info.tagName, std::string("v2.3.4"));
    ASSERT_EQ(info.version.major, 2);
    ASSERT_EQ(info.version.minor, 3);
    ASSERT_EQ(info.version.patch, 4);
    // tag_name overwritten by non-string -> rejected
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.2.3","tag_name":null,"draft":false,"prerelease":false,"assets":[]})", info));
    // duplicate asset fields & duplicate assets array -> last wins
    const char* dupAssets = R"({
        "tag_name": "v1.4.0",
        "draft": false,
        "prerelease": false,
        "assets": [
            {"name": "Old.exe", "size": 10, "browser_download_url": "https://github.com/2-sa/SwiftShot/Old.exe"}
        ],
        "assets": [
            {
                "name": "First.exe",
                "name": "SwiftShot-Setup.exe",
                "size": 111,
                "size": 222,
                "browser_download_url": "https://evil.example/bad.exe",
                "browser_download_url": "https://github.com/2-sa/SwiftShot/releases/download/v1.4.0/SwiftShot-Setup.exe"
            }
        ]
    })";
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(dupAssets, info));
    ASSERT_EQ(info.assets.size(), static_cast<size_t>(1));
    ASSERT_EQ(info.assets[0].name, std::string("SwiftShot-Setup.exe"));
    ASSERT_EQ(info.assets[0].sizeBytes, static_cast<uint64_t>(222));
}

SWIFTSHOT_TEST(TryParseLatestRelease_EscapedKeysTrailingGarbageAndStrictSkippedValidation) {
    UpdateReleaseInfo info;
    // Escaped key name matching tag_name
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag\u005fname":"v1.5.0","draft":false,"prerelease":false,"assets":[]})", info));
    ASSERT_EQ(info.tagName, std::string("v1.5.0"));

    // Trailing garbage rejected
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"tag_name":"v1.2.3","draft":false,"prerelease":false,"assets":[]} trailing)", info));
    ASSERT_TRUE(info.tagName.empty());

    // Control char inside skipped unknown string rejected
    std::string skippedCtrl = R"({"unknown":"ok_bad","tag_name":"v1.2.3","draft":false,"prerelease":false,"assets":[]})";
    skippedCtrl[skippedCtrl.find("ok_bad") + 2] = '\x07';
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(skippedCtrl, info));

    // Invalid \uXXXX inside skipped unknown string rejected
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"unknown":"bad\u123G","tag_name":"v1.2.3","draft":false,"prerelease":false,"assets":[]})", info));

    // Invalid escape sequence inside skipped unknown string rejected
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(
        R"({"unknown":"bad\q","tag_name":"v1.2.3","draft":false,"prerelease":false,"assets":[]})", info));

    // Depth limit on skipped nested arrays: root '{' is depth 1, so 31 '[' => depth 32 (allowed), 32 '[' => depth 33 (rejected)
    std::string depth32 = R"({"skip":)" + std::string(31, '[') + std::string(31, ']') + R"(,"tag_name":"v1.2.3","assets":[]})";
    std::string depth33 = R"({"skip":)" + std::string(32, '[') + std::string(32, ']') + R"(,"tag_name":"v1.2.3","assets":[]})";
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(depth32, info));
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(depth33, info));

    // Depth limit on skipped nested objects: depth 32 allowed, depth 33 rejected
    std::string objDepth32 = R"({"tag_name":"v1.2.3","skip":)";
    for (int i = 0; i < 31; ++i) objDepth32 += R"({"a":)";
    objDepth32 += "1";
    for (int i = 0; i < 31; ++i) objDepth32 += "}";
    objDepth32 += "}";
    ASSERT_TRUE(GitHubReleaseParser::TryParseLatestRelease(objDepth32, info));

    std::string objDepth33 = R"({"tag_name":"v1.2.3","skip":)";
    for (int i = 0; i < 32; ++i) objDepth33 += R"({"a":)";
    objDepth33 += "1";
    for (int i = 0; i < 32; ++i) objDepth33 += "}";
    objDepth33 += "}";
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(objDepth33, info));
}

SWIFTSHOT_TEST(TryParseLatestRelease_Huge500AssetsAndAdversarialPayloads) {
    using Clock = std::chrono::steady_clock;

    const std::string typicalJson = MakeRealisticReleaseJson(10);
    const std::string hugeJson = MakeRealisticReleaseJson(500);
    const std::string advObjs = MakeAdversarialArrayJson("{}", 1900000);
    const std::string advNums = MakeAdversarialArrayJson("0", 1900000);
    const std::string nestedAdv =
        std::string(R"({"ignored":)") + advObjs + R"(,"tag_name":"v1.1.15","draft":false,"prerelease":false,"assets":[]})";

    auto bench = [](const std::string& json, int iters, bool expectOk, UpdateReleaseInfo& lastOut) {
        std::vector<double> times;
        times.reserve(static_cast<size_t>(iters));
        for (int i = 0; i < iters; ++i) {
            UpdateReleaseInfo out;
            const auto t0 = Clock::now();
            const bool ok = GitHubReleaseParser::TryParseLatestRelease(json, out);
            const auto t1 = Clock::now();
            ASSERT_EQ(ok, expectOk);
            times.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            lastOut = std::move(out);
        }
        return MedianMs(times);
    };

    UpdateReleaseInfo typicalOut;
    const double typicalMs = bench(typicalJson, 25, true, typicalOut);
    ASSERT_EQ(typicalOut.tagName, std::string("v1.1.15"));
    ASSERT_EQ(typicalOut.assets.size(), static_cast<size_t>(10));

    UpdateReleaseInfo hugeOut;
    const double hugeMs = bench(hugeJson, 5, true, hugeOut);
    ASSERT_EQ(hugeOut.tagName, std::string("v1.1.15"));
    ASSERT_EQ(hugeOut.htmlUrl, std::string("https://github.com/2-sa/SwiftShot/releases/tag/v1.1.15"));
    ASSERT_EQ(hugeOut.assets.size(), static_cast<size_t>(500));
    ASSERT_EQ(hugeOut.assets[498].name, std::string("SwiftShot-Setup.exe"));
    ASSERT_EQ(hugeOut.assets[499].name, std::string("SHA256SUMS.txt"));
    ASSERT_EQ(hugeOut.assets[499].sizeBytes, static_cast<uint64_t>(280000 + 499 * 17));

    UpdateReleaseInfo advObjsOut;
    const double advObjsMs = bench(advObjs, 3, false, advObjsOut);
    ASSERT_TRUE(advObjsOut.assets.empty());

    UpdateReleaseInfo advNumsOut;
    const double advNumsMs = bench(advNums, 3, false, advNumsOut);
    ASSERT_TRUE(advNumsOut.assets.empty());

    UpdateReleaseInfo nestedAdvOut;
    const double nestedAdvMs = bench(nestedAdv, 3, true, nestedAdvOut);
    ASSERT_EQ(nestedAdvOut.tagName, std::string("v1.1.15"));

    std::cout << std::fixed << std::setprecision(3)
              << "[PERF] UpdateManifest: typical10=" << typicalMs << " ms"
              << " | huge500=" << hugeMs << " ms"
              << " | advObjs=" << advObjsMs << " ms"
              << " | advNums=" << advNumsMs << " ms"
              << " | nestedAdvObjs=" << nestedAdvMs << " ms\n";
}
