#include "app/UpdateService.hpp"

#include "core/Settings.hpp"

#include <Windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace snapzero {

namespace {

constexpr const char* kLatestReleaseApiUrl =
    "https://api.github.com/repos/2-sa/SnapZero/releases/latest";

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

std::wstring GetFinalUrl(HINTERNET request) {
    DWORD size = 0;
    WinHttpQueryOption(request, WINHTTP_OPTION_URL, nullptr, &size);
    if (size == 0) return {};
    std::wstring url(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryOption(request, WINHTTP_OPTION_URL, url.data(), &size)) {
        return {};
    }
    if (!url.empty() && url.back() == L'\0') {
        url.pop_back();
    }
    return url;
}

bool CrackHttpsUrl(
    const std::string& url,
    std::wstring& outHost,
    std::wstring& outPath,
    INTERNET_PORT& outPort) {
    if (!GitHubReleaseParser::IsAllowedGitHubHost(url)) {
        return false;
    }
    const std::wstring wUrl = Utf8ToWide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &parts)) {
        return false;
    }
    if (parts.nScheme != INTERNET_SCHEME_HTTPS) {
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

bool HttpGetToString(
    const std::string& url,
    const std::wstring& userAgent,
    const std::wstring& acceptHeader,
    DWORD timeoutMs,
    std::string& outBody,
    std::wstring& outError) {
    outBody.clear();
    outError.clear();

    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    if (!CrackHttpsUrl(url, host, path, port)) {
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
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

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

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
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

    const std::wstring finalUrl = GetFinalUrl(request);
    if (!finalUrl.empty() && !GitHubReleaseParser::IsAllowedGitHubHost(WideToUtf8(finalUrl))) {
        outError = L"وجهة إعادة التوجيه غير موثوقة.";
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
            WINHTTP_NO_HEADER_INDEX) ||
        statusCode < 200 || statusCode >= 300) {
        outError = L"استجابة غير متوقعة من GitHub.";
        return false;
    }

    constexpr size_t kMaxBytes = 2 * 1024 * 1024;
    std::vector<char> chunk(16384);
    DWORD bytesRead = 0;
    while (WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead) && bytesRead > 0) {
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

    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    if (!CrackHttpsUrl(url, host, path, port)) {
        outError = L"رابط التنزيل غير مسموح.";
        return false;
    }

    WinHttpHandle session(WinHttpOpen(
        userAgent.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session) {
        outError = L"تعذّر تهيئة التنزيل.";
        return false;
    }
    WinHttpSetTimeouts(session, 15000, 15000, 30000, 120000);

    WinHttpHandle connect(WinHttpConnect(session, host.c_str(), port, 0));
    if (!connect) {
        outError = L"تعذّر الاتصال بخادم التنزيل.";
        return false;
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connect, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) {
        outError = L"تعذّر بدء التنزيل.";
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        outError = L"تعذّر تنزيل التحديث.";
        return false;
    }

    const std::wstring finalUrl = GetFinalUrl(request);
    if (!finalUrl.empty() && !GitHubReleaseParser::IsAllowedGitHubHost(WideToUtf8(finalUrl))) {
        outError = L"وجهة تنزيل غير موثوقة.";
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
            WINHTTP_NO_HEADER_INDEX) ||
        statusCode < 200 || statusCode >= 300) {
        outError = L"تعذّر تنزيل ملف التثبيت.";
        return false;
    }

    uint64_t contentLength = 0;
    wchar_t lenBuf[64]{};
    DWORD lenBufSize = sizeof(lenBuf);
    if (WinHttpQueryHeaders(
            request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
            lenBuf, &lenBufSize, WINHTTP_NO_HEADER_INDEX)) {
        contentLength = _wcstoui64(lenBuf, nullptr, 10);
    }

    std::ofstream out(destPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        outError = L"تعذّر حفظ ملف التحديث المؤقت.";
        return false;
    }

    std::vector<char> chunk(65536);
    DWORD bytesRead = 0;
    uint64_t totalRead = 0;
    int lastPercent = -1;

    while (WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead) && bytesRead > 0) {
        out.write(chunk.data(), bytesRead);
        if (!out.good()) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(destPath, ec);
            outError = L"تعذّرت كتابة ملف التحديث.";
            return false;
        }
        totalRead += bytesRead;
        if (onProgress && contentLength > 0) {
            const int pct = static_cast<int>(std::min<uint64_t>(100, (totalRead * 100) / contentLength));
            if (pct != lastPercent) {
                lastPercent = pct;
                onProgress(pct);
            }
        }
    }

    out.flush();
    out.close();
    if (totalRead == 0) {
        std::error_code ec;
        std::filesystem::remove(destPath, ec);
        outError = L"ملف التحديث فارغ.";
        return false;
    }
    if (onProgress) {
        onProgress(100);
    }
    return true;
}

bool ComputeFileSha256Hex(const std::wstring& filePath, std::string& outHexLower) {
    outHexLower.clear();
    std::ifstream in(filePath, std::ios::binary);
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
            while (in.good()) {
                in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const std::streamsize got = in.gcount();
                if (got > 0) {
                    if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) < 0) {
                        break;
                    }
                }
            }
            UCHAR digest[32]{};
            if (in.eof() && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0) {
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
        SNAPZERO_VERSION_MAJOR,
        SNAPZERO_VERSION_MINOR,
        SNAPZERO_VERSION_PATCH,
    };
}

std::wstring UpdateService::CurrentVersionLabel() const {
    return Utf8ToWide(_currentVersion.ToTagString());
}

UpdateCheckResult UpdateService::CheckForUpdate() const {
    const std::wstring ua = L"SnapZero/" + Utf8ToWide(_currentVersion.ToTagString());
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
    std::wstring& outError) const {
    outInstallerPath.clear();
    outError.clear();

    const ReleaseAssetInfo* installerAsset = FindAsset(release, InstallerAssetName);
    const ReleaseAssetInfo* sumsAsset = FindAsset(release, ChecksumsAssetName);
    if (!installerAsset || !sumsAsset) {
        outError = L"ملفات الإصدار أو التحقق ناقصة.";
        return false;
    }

    const std::wstring ua = L"SnapZero/" + Utf8ToWide(_currentVersion.ToTagString());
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
    const auto tempDir = std::filesystem::temp_directory_path() / "SnapZeroUpdates";
    std::filesystem::create_directories(tempDir, ec);
    const std::wstring destPath = (tempDir / (release.tagName + "-SnapZero-Setup.exe")).wstring();

    if (!HttpDownloadToFile(installerAsset->downloadUrl, ua, destPath, onProgress, outError)) {
        return false;
    }

    std::string actualSha;
    if (!ComputeFileSha256Hex(destPath, actualSha) || actualSha != expectedSha) {
        std::filesystem::remove(destPath, ec);
        outError = L"فشل التحقق من سلامة الملف (SHA-256).";
        return false;
    }

    outInstallerPath = destPath;
    return true;
}

bool UpdateService::LaunchInstaller(const std::wstring& installerPath) const {
    if (installerPath.empty()) {
        return false;
    }
    const auto workDir = std::filesystem::path(installerPath).parent_path().wstring();
    HINSTANCE res = ShellExecuteW(
        nullptr, L"open", installerPath.c_str(), nullptr,
        workDir.empty() ? nullptr : workDir.c_str(), SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}

} // namespace snapzero
