#include "TestRunner.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string ReadAllText(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

SWIFTSHOT_TEST(PrivacyAudit_NoForbiddenNetworkingOrTelemetryOutsideUpdateService) {
    const std::filesystem::path root = SWIFTSHOT_SOURCE_DIR;
    const std::filesystem::path srcDir = root / "src";
    ASSERT_TRUE(std::filesystem::exists(srcDir));

    constexpr std::array<const char*, 8> kGloballyForbidden = {
        "wininet",
        "winsock",
        "ws2_32",
        "urldownloadtofile",
        "libcurl",
        "curl/curl.h",
        "telemetry",
        "snapzero",
    };

    const std::array<std::filesystem::path, 2> scanDirs = {srcDir, root / "tools"};
    for (const auto& dir : scanDirs) {
        if (!std::filesystem::exists(dir)) continue;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            const auto ext = ToLowerAscii(entry.path().extension().string());
            if (ext != ".h" && ext != ".hpp" && ext != ".cpp" && ext != ".rc" && ext != ".m" && ext != ".mm") {
                continue;
            }

            const std::string content = ToLowerAscii(ReadAllText(entry.path()));
            const std::string rel = std::filesystem::relative(entry.path(), root).generic_string();

            for (const char* token : kGloballyForbidden) {
                if (content.find(token) != std::string::npos) {
                    swiftshot::test::Fail(__FILE__, __LINE__, rel + " contains forbidden token: " + token);
                }
            }

            const bool isWinUpdateService = (rel == "src/app/UpdateService.cpp");
            if (!isWinUpdateService && content.find("winhttp") != std::string::npos) {
                swiftshot::test::Fail(__FILE__, __LINE__, rel + " must not reference winhttp outside src/app/UpdateService.cpp");
            }

            const bool isMacUpdateService = (rel == "src/macos/UpdateServiceMac.mm");
            if (!isMacUpdateService && content.find("nsurlsession") != std::string::npos) {
                swiftshot::test::Fail(__FILE__, __LINE__, rel + " must not reference nsurlsession outside src/macos/UpdateServiceMac.mm");
            }
            if (!isMacUpdateService && content.find("cfnetwork") != std::string::npos) {
                swiftshot::test::Fail(__FILE__, __LINE__, rel + " must not reference cfnetwork outside src/macos/UpdateServiceMac.mm");
            }
        }
    }

    // Check CMakeLists.txt for forbidden networking link libraries and legacy branding tokens.
    const std::filesystem::path cmakePath = root / "CMakeLists.txt";
    if (std::filesystem::exists(cmakePath)) {
        const std::string cmakeContent = ToLowerAscii(ReadAllText(cmakePath));
        constexpr std::array<const char*, 6> kForbiddenCmakeTokens = {
            "wininet",
            "ws2_32",
            "urlmon",
            "libcurl",
            "curl/curl.h",
            "snapzero",
        };
        for (const char* token : kForbiddenCmakeTokens) {
            if (cmakeContent.find(token) != std::string::npos) {
                swiftshot::test::Fail(__FILE__, __LINE__, std::string("CMakeLists.txt contains forbidden token: ") + token);
            }
        }
    }

    // Verify Windows UpdateService.cpp only targets the expected GitHub Releases endpoint and checks hosts.
    const std::filesystem::path updateServicePath = srcDir / "app" / "UpdateService.cpp";
    if (std::filesystem::exists(updateServicePath)) {
        const std::string updateContent = ReadAllText(updateServicePath);
        ASSERT_TRUE(updateContent.find("api.github.com") != std::string::npos);
        ASSERT_TRUE(updateContent.find("/repos/2-sa/SwiftShot/releases/latest") != std::string::npos);
        ASSERT_TRUE(updateContent.find("IsAllowedGitHubHost") != std::string::npos);
    }

    // Verify macOS UpdateServiceMac.mm (when present) only targets the expected GitHub Releases endpoint
    // and enforces host allowlisting on both initial requests and HTTP redirects.
    const std::filesystem::path macUpdateServicePath = srcDir / "macos" / "UpdateServiceMac.mm";
    if (std::filesystem::exists(macUpdateServicePath)) {
        const std::string macUpdateContent = ReadAllText(macUpdateServicePath);
        ASSERT_TRUE(macUpdateContent.find("api.github.com") != std::string::npos);
        ASSERT_TRUE(macUpdateContent.find("/repos/2-sa/SwiftShot/releases/latest") != std::string::npos);
        ASSERT_TRUE(macUpdateContent.find("IsAllowedGitHubHost") != std::string::npos);
        ASSERT_TRUE(macUpdateContent.find("willPerformHTTPRedirection") != std::string::npos);
    }
}
