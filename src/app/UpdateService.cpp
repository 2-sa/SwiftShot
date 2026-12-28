#include "app/UpdateService.hpp"

#include "core/Settings.hpp"

#include <Windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace swiftshot {

namespace {

constexpr const char* kLatestReleaseApiUrl =
    "https://api.github.com/repos/2-sa/SwiftShot/releases/latest";
constexpr int kMaxRedirects = 5;
constexpr uint64_t kMaxDownloadBytes = 50ULL * 1024 * 1024; // 50 MB safety cap

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET h) : handle(h) {}
    ~WinHttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const noexcept { return handle; }
    explicit operator bool() const noexcept { return handle != nullptr; }
};

std::wstring GetHeaderString(HINTERNET request, DWORD queryFlag) {
    DWORD size = 0;
    WinHttpQueryHeaders(request, queryFlag, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (size == 0) return {};
    std::wstring out(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, queryFlag, WINHTTP_HEADER_NAME_BY_INDEX, out.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    while (!out.empty() && out.back() == L'\0') {
        out.pop_back();
    }
    return out;
}

bool CrackHttpsUrl(
    const std::string& url,
    std::wstring& outHost,
    std::wstring& outPath,
    INTERNET_PORT& outPort) {
    for (unsigned char ch : url) {
        if (ch < 0x20) {
            return false;
        }
    }
    if (!GitHubReleaseParser::IsAllowedGitHubHost(url)) {
        return false;
    }
    const std::wstring wUrl = Utf8ToWide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &parts)) {
        return false;
    }
    if (parts.nScheme != INTERNET_SCHEME_HTTPS
        || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT
        || parts.dwUserNameLength > 0
        || parts.dwPasswordLength > 0) {
        return false;
    }
    outHost.assign(parts.lpszHostName, parts.dwHostNameLength);
    outPath.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength > 0) {
        outPath.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }
    outPort = parts.nPort;
    return true;
}

// Opens an HTTPS GET request, manually following redirects ONLY to allowed GitHub HTTPS hosts.
bool SendValidatedGet(
    const std::string& initialUrl,
    const std::wstring& userAgent,
    const std::wstring& acceptHeader,
    DWORD connectTimeoutMs,
    DWORD receiveTimeoutMs,
    WinHttpHandle& outSession,
    WinHttpHandle& outConnect,
    WinHttpHandle& outRequest,
    std::wstring& outError) {
    std::string currentUrl = initialUrl;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        std::wstring host;
        std::wstring path;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        if (!CrackHttpsUrl(currentUrl, host, path, port)) {
            outError = L"رابط التحديث غير مسموح.";
            return false;
        }

        WinHttpHandle session(WinHttpOpen(
            userAgent.c_str(),
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0));
        if (!session) {
            outError = L"تعذّر تهيئة الاتصال.";
            return false;
        }
        WinHttpSetTimeouts(session, connectTimeoutMs, connectTimeoutMs, connectTimeoutMs, receiveTimeoutMs);
        // Ensure TLS 1.2+ is enabled even on older Windows 10 builds.
        DWORD tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | 0x00002000u /* TLS 1.3 */;
        if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags))) {
            tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags));
        }

        WinHttpHandle connect(WinHttpConnect(session, host.c_str(), port, 0));
        if (!connect) {
            outError = L"تعذّر الاتصال بخادم GitHub.";
            return false;
        }

        WinHttpHandle request(WinHttpOpenRequest(
            connect, L"GET", path.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!request) {
            outError = L"تعذّر إنشاء طلب التحديث.";
            return false;
        }

        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

        if (!acceptHeader.empty()) {
            const std::wstring hdr = L"Accept: " + acceptHeader + L"\r\n";
            WinHttpAddRequestHeaders(request, hdr.c_str(), static_cast<DWORD>(hdr.size()), WINHTTP_ADDREQ_FLAG_ADD);
        }

        if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request, nullptr)) {
            outError = L"تعذّر الوصول إلى GitHub.";
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(
                request,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX)) {
            outError = L"تعذّرت قراءة استجابة الخادم.";
            return false;
        }

        if (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308) {
            const std::wstring loc = GetHeaderString(request, WINHTTP_QUERY_LOCATION);
            const std::string locUtf8 = WideToUtf8(loc);
            if (locUtf8.empty() || !GitHubReleaseParser::IsAllowedGitHubHost(locUtf8)) {
                outError = L"وجهة إعادة التوجيه غير موثوقة.";
                return false;
            }
            currentUrl = locUtf8;
            continue;
        }

        if (statusCode < 200 || statusCode >= 300) {
            outError = L"استجابة غير متوقعة من GitHub.";
            return false;
        }

        outSession.handle = session.handle;
        session.handle = nullptr;
        outConnect.handle = connect.handle;
        connect.handle = nullptr;
        outRequest.handle = request.handle;
        request.handle = nullptr;
        return true;
    }

    outError = L"تجاوز عدد عمليات إعادة التوجيه المسموح.";
    return false;
}

bool HttpGetToString(
    const std::string& url,
    const std::wstring& userAgent,
    const std::wstring& acceptHeader,
    DWORD timeoutMs,
    std::string& outBody,
    std::wstring& outError) {
    outBody.clear();
    outError.clear();

    WinHttpHandle session;
    WinHttpHandle connect;
    WinHttpHandle request;
    if (!SendValidatedGet(url, userAgent, acceptHeader, timeoutMs, timeoutMs, session, connect, request, outError)) {
        return false;
    }

    constexpr size_t kMaxBytes = 2 * 1024 * 1024;
    std::vector<char> chunk(16384);
    for (;;) {
        DWORD bytesRead = 0;
        if (!WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead)) {
            outError = L"انقطع الاتصال أثناء القراءة.";
            return false;
        }
        if (bytesRead == 0) {
            break;
        }
        if (outBody.size() + bytesRead > kMaxBytes) {
            outError = L"حجم بيانات الإصدار غير متوقع.";
            return false;
        }
        outBody.append(chunk.data(), bytesRead);
    }
    return true;
}

bool HttpDownloadToFile(
    const std::string& url,
    const std::wstring& userAgent,
    const std::wstring& destPath,
    const std::function<void(int)>& onProgress,
    std::wstring& outError) {
    outError.clear();

    WinHttpHandle session;
    WinHttpHandle connect;
    WinHttpHandle request;
    if (!SendValidatedGet(url, userAgent, L"", 15000, 120000, session, connect, request, outError)) {
        return false;
    }

    uint64_t contentLength = 0;
    const std::wstring lenStr = GetHeaderString(request, WINHTTP_QUERY_CONTENT_LENGTH);
    if (!lenStr.empty()) {
        contentLength = _wcstoui64(lenStr.c_str(), nullptr, 10);
        if (contentLength > kMaxDownloadBytes) {
            outError = L"حجم ملف التحديث يتجاوز الحد المسموح.";
            return false;
        }
    }

    std::ofstream out(std::filesystem::path(destPath), std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        outError = L"تعذّر حفظ ملف التحديث المؤقت.";
        return false;
    }

    std::vector<char> chunk(65536);
    uint64_t totalRead = 0;
    int lastPercent = -1;
    std::error_code ec;

    for (;;) {
        DWORD bytesRead = 0;
        if (!WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead)) {
            out.close();
            std::filesystem::remove(destPath, ec);
            outError = L"انقطع التنزيل قبل اكتماله.";
            return false;
        }
        if (bytesRead == 0) {
            break;
        }
        totalRead += bytesRead;
        if (totalRead > kMaxDownloadBytes) {
            out.close();
            std::filesystem::remove(destPath, ec);
            outError = L"حجم ملف التحديث يتجاوز الحد المسموح.";
            return false;
        }
        out.write(chunk.data(), bytesRead);
        if (!out.good()) {
            out.close();
            std::filesystem::remove(destPath, ec);
            outError = L"تعذّرت كتابة ملف التحديث.";
            return false;
        }
        if (onProgress && contentLength > 0) {
            const int pct = static_cast<int>(std::min<uint64_t>(100, (totalRead * 100) / contentLength));
            if (pct != lastPercent) {
                lastPercent = pct;
                onProgress(pct);
            }
        }
    }

    out.flush();
    const bool flushOk = out.good();
    out.close();
    if (!flushOk || totalRead == 0) {
        std::filesystem::remove(destPath, ec);
        outError = flushOk ? L"ملف التحديث فارغ." : L"تعذّر حفظ ملف التحديث على القرص.";
        return false;
    }
    if (onProgress) {
        onProgress(100);
    }
    return true;
}

bool ComputeFileSha256Hex(const std::wstring& filePath, std::string& outHexLower) {
    outHexLower.clear();
    std::ifstream in(std::filesystem::path(filePath), std::ios::binary);
    if (!in.is_open()) {
        return false;
    }

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) {
        return false;
    }

    DWORD hashObjSize = 0;
    DWORD cbData = 0;
    bool ok = false;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjSize), sizeof(hashObjSize), &cbData, 0) >= 0) {
        std::vector<UCHAR> hashObj(hashObjSize);
        if (BCryptCreateHash(alg, &hash, hashObj.data(), hashObjSize, nullptr, 0, 0) >= 0) {
            std::vector<char> buf(65536);
            bool hashOk = true;
            while (in.good()) {
                in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const std::streamsize got = in.gcount();
                if (got > 0) {
                    if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) < 0) {
                        hashOk = false;
                        break;
                    }
                }
            }
            UCHAR digest[32]{};
            if (hashOk && in.eof() && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0) {
                char hex[65]{};
                for (size_t i = 0; i < 32; ++i) {
                    std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
                }
                outHexLower.assign(hex, 64);
                ok = true;
            }
            BCryptDestroyHash(hash);
        }
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

const ReleaseAssetInfo* FindAsset(const UpdateReleaseInfo& release, const char* name) {
    for (const auto& a : release.assets) {
        if (_stricmp(a.name.c_str(), name) == 0) {
            return &a;
        }
    }
    return nullptr;
}

} // namespace

UpdateService::UpdateService() {
    _currentVersion = SemVer{
        SWIFTSHOT_VERSION_MAJOR,
        SWIFTSHOT_VERSION_MINOR,
        SWIFTSHOT_VERSION_PATCH,
    };
}

std::wstring UpdateService::CurrentVersionLabel() const {
    return Utf8ToWide(_currentVersion.ToTagString());
}

UpdateCheckResult UpdateService::CheckForUpdate() const {
    const std::wstring ua = L"SwiftShot/" + Utf8ToWide(_currentVersion.ToTagString());
    std::string body;
    std::wstring err;
    if (!HttpGetToString(kLatestReleaseApiUrl, ua, L"application/vnd.github+json", 15000, body, err)) {
        return UpdateCheckResult{UpdateCheckStatus::Error, std::nullopt, err};
    }

    UpdateReleaseInfo release;
    if (!GitHubReleaseParser::TryParseLatestRelease(body, release)) {
        return UpdateCheckResult{UpdateCheckStatus::Error, std::nullopt, L"بيانات الإصدار غير صالحة."};
    }

    if (GitHubReleaseParser::IsUpdateAvailable(_currentVersion, release.version)) {
        return UpdateCheckResult{UpdateCheckStatus::UpdateAvailable, std::move(release), {}};
    }
    return UpdateCheckResult{UpdateCheckStatus::UpToDate, std::move(release), {}};
}

bool UpdateService::DownloadAndVerifyInstaller(
    const UpdateReleaseInfo& release,
    const std::function<void(int)>& onProgress,
    std::wstring& outInstallerPath,
    std::string& outVerifiedSha256,
    std::wstring& outError) const {
    outInstallerPath.clear();
    outVerifiedSha256.clear();
    outError.clear();

    const ReleaseAssetInfo* installerAsset = FindAsset(release, InstallerAssetName);
    const ReleaseAssetInfo* sumsAsset = FindAsset(release, ChecksumsAssetName);
    if (!installerAsset || !sumsAsset) {
        outError = L"ملفات الإصدار أو التحقق ناقصة.";
        return false;
    }

    const std::wstring ua = L"SwiftShot/" + Utf8ToWide(_currentVersion.ToTagString());
    std::string sumsText;
    if (!HttpGetToString(sumsAsset->downloadUrl, ua, L"text/plain", 15000, sumsText, outError)) {
        return false;
    }

    std::string expectedSha;
    if (!GitHubReleaseParser::TryFindExpectedSha256(sumsText, InstallerAssetName, expectedSha)) {
        outError = L"تعذّر إيجاد بصمة التحقق لهذا الإصدار.";
        return false;
    }

    std::error_code ec;
    const auto baseTemp = std::filesystem::temp_directory_path(ec);
    if (ec) {
        outError = L"تعذّر الوصول لمجلد الملفات المؤقتة.";
        return false;
    }
    const auto tempDir = baseTemp / "SwiftShotUpdates";
    const DWORD preAttrs = GetFileAttributesW(tempDir.c_str());
    if (preAttrs != INVALID_FILE_ATTRIBUTES && (preAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        outError = L"مجلد التحديث المؤقت غير آمن.";
        return false;
    }
    std::filesystem::create_directories(tempDir, ec);
    const DWORD postAttrs = GetFileAttributesW(tempDir.c_str());
    if (postAttrs == INVALID_FILE_ATTRIBUTES || (postAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        outError = L"تعذّر تجهيز مجلد التحديث المؤقت.";
        return false;
    }

    // Clean stale update installers so temp storage never accumulates.
    for (const auto& entry : std::filesystem::directory_iterator(tempDir, ec)) {
        if (entry.is_regular_file()) {
            std::error_code rmEc;
            std::filesystem::remove(entry.path(), rmEc);
        }
    }

    const std::wstring destPath = (tempDir / (release.version.ToTagString() + "-SwiftShot-Setup.exe")).wstring();

    if (!HttpDownloadToFile(installerAsset->downloadUrl, ua, destPath, onProgress, outError)) {
        return false;
    }

    if (!VerifyFileSha256(destPath, expectedSha)) {
        std::filesystem::remove(std::filesystem::path(destPath), ec);
        outError = L"فشل التحقق من سلامة الملف (SHA-256).";
        return false;
    }

    outInstallerPath = destPath;
    outVerifiedSha256 = std::move(expectedSha);
    return true;
}

bool UpdateService::VerifyFileSha256(const std::wstring& filePath, const std::string& expectedShaHexLower) {
    if (filePath.empty() || expectedShaHexLower.size() != 64) {
        return false;
    }
    std::string actualSha;
    return ComputeFileSha256Hex(filePath, actualSha) && actualSha == expectedShaHexLower;
}

bool UpdateService::LaunchInstaller(const std::wstring& installerPath, bool silent) const {
    if (installerPath.empty()) {
        return false;
    }
    const auto workDir = std::filesystem::path(installerPath).parent_path().wstring();
    std::wstring cmdLine = L"\"" + installerPath + L"\"";
    if (silent) {
        cmdLine += L" --silent";
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (silent) {
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
    }
    PROCESS_INFORMATION pi{};
    const DWORD flags = silent ? CREATE_NO_WINDOW : 0;
    if (!CreateProcessW(
            installerPath.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            flags,
            nullptr,
            workDir.empty() ? nullptr : workDir.c_str(),
            &si,
            &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace swiftshot
