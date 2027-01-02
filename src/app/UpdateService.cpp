#include "app/UpdateService.hpp"

#include "core/Settings.hpp"

#include <Windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <vector>

namespace swiftshot {

namespace {

constexpr const char* kLatestReleaseApiUrl =
    "https://api.github.com/repos/2-sa/SwiftShot/releases/latest";
constexpr int kMaxRedirects = 5;
constexpr uint64_t kMaxDownloadBytes = 50ULL * 1024 * 1024; // 50 MB safety cap
constexpr uint64_t kMaxMetadataBytes = 2ULL * 1024 * 1024;  // 2 MB cap on decompressed metadata
constexpr DWORD kMaxResolveTimeoutMs = 10000;
constexpr DWORD kMetadataTimeoutMs = 15000;
constexpr DWORD kDownloadConnectTimeoutMs = 15000;
constexpr DWORD kDownloadReceiveTimeoutMs = 25000;
constexpr int kMaxResumeRetries = 2;
constexpr std::array<DWORD, kMaxResumeRetries> kResumeRetryBackoffMs = {1000, 2000};

#ifndef WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL
constexpr DWORD kWinHttpOptionEnableHttpProtocol = 133;
#else
constexpr DWORD kWinHttpOptionEnableHttpProtocol = WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL;
#endif

#ifndef WINHTTP_PROTOCOL_FLAG_HTTP2
constexpr DWORD kWinHttpProtocolFlagHttp2 = 0x1;
#else
constexpr DWORD kWinHttpProtocolFlagHttp2 = WINHTTP_PROTOCOL_FLAG_HTTP2;
#endif

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET h) : handle(h) {}
    ~WinHttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    WinHttpHandle(WinHttpHandle&& other) noexcept : handle(other.handle) {
        other.handle = nullptr;
    }
    WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
        if (this != &other) {
            if (handle) WinHttpCloseHandle(handle);
            handle = other.handle;
            other.handle = nullptr;
        }
        return *this;
    }
    operator HINTERNET() const noexcept { return handle; }
    explicit operator bool() const noexcept { return handle != nullptr; }
};

struct CachedSha256Alg {
    BCRYPT_ALG_HANDLE handle = nullptr;
    DWORD hashObjSize = 0;

    CachedSha256Alg() {
        if (BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) {
            DWORD cbData = 0;
            if (BCryptGetProperty(
                    handle,
                    BCRYPT_OBJECT_LENGTH,
                    reinterpret_cast<PUCHAR>(&hashObjSize),
                    sizeof(hashObjSize),
                    &cbData,
                    0) < 0 || hashObjSize == 0) {
                BCryptCloseAlgorithmProvider(handle, 0);
                handle = nullptr;
                hashObjSize = 0;
            }
        } else {
            handle = nullptr;
        }
    }

    ~CachedSha256Alg() {
        if (handle) {
            BCryptCloseAlgorithmProvider(handle, 0);
        }
    }

    CachedSha256Alg(const CachedSha256Alg&) = delete;
    CachedSha256Alg& operator=(const CachedSha256Alg&) = delete;
};

const CachedSha256Alg& GetSha256Alg() {
    static const CachedSha256Alg instance;
    return instance;
}

class StreamingSha256 {
public:
    StreamingSha256() = default;
    ~StreamingSha256() {
        Destroy();
    }
    StreamingSha256(const StreamingSha256&) = delete;
    StreamingSha256& operator=(const StreamingSha256&) = delete;

    bool Reset() {
        Destroy();
        const auto& alg = GetSha256Alg();
        if (!alg.handle || alg.hashObjSize == 0) {
            return false;
        }
        _hashObj.resize(alg.hashObjSize);
        return BCryptCreateHash(
            alg.handle, &_hash, _hashObj.data(), alg.hashObjSize, nullptr, 0, 0) >= 0;
    }

    bool Update(const void* data, size_t size) {
        if (!_hash) {
            return false;
        }
        if (size == 0) {
            return true;
        }
        return BCryptHashData(
            _hash,
            const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(data)),
            static_cast<ULONG>(size),
            0) >= 0;
    }

    bool FinalizeHexLower(std::string& outHexLower) {
        outHexLower.clear();
        if (!_hash) {
            return false;
        }
        UCHAR digest[32]{};
        const bool ok = BCryptFinishHash(_hash, digest, sizeof(digest), 0) >= 0;
        Destroy();
        if (!ok) {
            return false;
        }
        static constexpr char kHexLut[16] = {
            '0', '1', '2', '3', '4', '5', '6', '7',
            '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
        };
        char hex[64];
        for (size_t i = 0; i < 32; ++i) {
            hex[i * 2] = kHexLut[(digest[i] >> 4) & 0x0Fu];
            hex[i * 2 + 1] = kHexLut[digest[i] & 0x0Fu];
        }
        outHexLower.assign(hex, 64);
        return true;
    }

private:
    void Destroy() {
        if (_hash) {
            BCryptDestroyHash(_hash);
            _hash = nullptr;
        }
    }

    std::vector<UCHAR> _hashObj;
    BCRYPT_HASH_HANDLE _hash = nullptr;
};

bool ConstantTimeEquals64(const std::string& a, const std::string& b) noexcept {
    if (a.size() != 64 || b.size() != 64) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < 64; ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool IsSafeHeaderValue(const std::wstring& value) noexcept {
    if (value.empty()) {
        return false;
    }
    for (wchar_t ch : value) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\0') {
            return false;
        }
    }
    return true;
}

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

WinHttpHandle CreateReusableSession(const std::wstring& userAgent, std::wstring& outError) {
    WinHttpHandle session(WinHttpOpen(
        userAgent.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session) {
        outError = L"تعذّر تهيئة الاتصال.";
        return {};
    }

    // Ensure TLS 1.2+ is enabled even on older Windows 10 builds.
    DWORD tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | 0x00002000u /* TLS 1.3 */;
    if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags))) {
        tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags));
    }

    // Enable HTTP/2 where supported (best-effort; ignore errors on older Windows).
    DWORD http2Flag = kWinHttpProtocolFlagHttp2;
    WinHttpSetOption(session, kWinHttpOptionEnableHttpProtocol, &http2Flag, sizeof(http2Flag));

    return session;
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

// Opens an HTTPS GET request on a reusable WinHTTP session, manually following redirects
// ONLY to allowed GitHub HTTPS hosts.
bool SendValidatedGet(
    HINTERNET session,
    const std::string& initialUrl,
    const std::wstring& acceptHeader,
    const std::wstring& extraHeaders,
    bool enableDecompression,
    DWORD connectTimeoutMs,
    DWORD receiveTimeoutMs,
    WinHttpHandle& outConnect,
    WinHttpHandle& outRequest,
    DWORD& outStatusCode,
    std::wstring& outError) {
    outStatusCode = 0;
    const DWORD resolveTimeoutMs = std::min<DWORD>(connectTimeoutMs, kMaxResolveTimeoutMs);
    WinHttpSetTimeouts(
        session,
        static_cast<int>(resolveTimeoutMs),
        static_cast<int>(connectTimeoutMs),
        static_cast<int>(connectTimeoutMs),
        static_cast<int>(receiveTimeoutMs));

    std::string currentUrl = initialUrl;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        std::wstring host;
        std::wstring path;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        if (!CrackHttpsUrl(currentUrl, host, path, port)) {
            outError = L"رابط التحديث غير مسموح.";
            return false;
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

        if (enableDecompression) {
            DWORD decompFlags = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &decompFlags, sizeof(decompFlags));
        }

        if (!acceptHeader.empty()) {
            const std::wstring hdr = L"Accept: " + acceptHeader + L"\r\n";
            WinHttpAddRequestHeaders(request, hdr.c_str(), static_cast<DWORD>(hdr.size()), WINHTTP_ADDREQ_FLAG_ADD);
        }

        if (!extraHeaders.empty()) {
            WinHttpAddRequestHeaders(
                request,
                extraHeaders.c_str(),
                static_cast<DWORD>(extraHeaders.size()),
                WINHTTP_ADDREQ_FLAG_ADD);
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

        outConnect = std::move(connect);
        outRequest = std::move(request);
        outStatusCode = statusCode;
        return true;
    }

    outError = L"تجاوز عدد عمليات إعادة التوجيه المسموح.";
    return false;
}

bool HttpGetToString(
    HINTERNET session,
    const std::string& url,
    const std::wstring& acceptHeader,
    DWORD timeoutMs,
    std::string& outBody,
    std::wstring& outError) {
    outBody.clear();
    outError.clear();

    WinHttpHandle connect;
    WinHttpHandle request;
    DWORD statusCode = 0;
    if (!SendValidatedGet(
            session,
            url,
            acceptHeader,
            L"",
            /*enableDecompression=*/true,
            timeoutMs,
            timeoutMs,
            connect,
            request,
            statusCode,
            outError)) {
        return false;
    }

    const std::wstring lenStr = GetHeaderString(request, WINHTTP_QUERY_CONTENT_LENGTH);
    if (!lenStr.empty()) {
        const uint64_t contentLen = _wcstoui64(lenStr.c_str(), nullptr, 10);
        if (contentLen > 0) {
            outBody.reserve(static_cast<size_t>(std::min<uint64_t>(contentLen, kMaxMetadataBytes)));
        }
    }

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
        if (outBody.size() + bytesRead > kMaxMetadataBytes) {
            outError = L"حجم بيانات الإصدار غير متوقع.";
            return false;
        }
        outBody.append(chunk.data(), bytesRead);
    }
    return true;
}

bool HttpDownloadToFile(
    HINTERNET session,
    const std::string& url,
    const std::wstring& destPath,
    const std::string& expectedSha256Lower,
    const std::function<void(int)>& onProgress,
    std::wstring& outError) {
    outError.clear();

    StreamingSha256 hasher;
    std::ofstream out;
    std::vector<char> chunk(65536);
    uint64_t totalRead = 0;
    uint64_t totalExpectedBytes = 0;
    std::wstring savedETag;
    int lastPercent = -1;
    std::error_code ec;

    auto cleanupFail = [&](const wchar_t* errMsg) {
        if (out.is_open()) {
            out.close();
        }
        std::filesystem::remove(destPath, ec);
        if (errMsg) {
            outError = errMsg;
        }
        return false;
    };

    for (int attempt = 0; attempt <= kMaxResumeRetries; ++attempt) {
        if (attempt > 0) {
            Sleep(kResumeRetryBackoffMs[static_cast<size_t>(attempt - 1)]);
        }

        const bool wantResume = (totalRead > 0 && !savedETag.empty());
        std::wstring extraHeaders;
        if (wantResume) {
            extraHeaders = L"Range: bytes=" + std::to_wstring(totalRead)
                + L"-\r\nIf-Range: " + savedETag + L"\r\n";
        }

        WinHttpHandle connect;
        WinHttpHandle request;
        DWORD statusCode = 0;
        if (!SendValidatedGet(
                session,
                url,
                L"",
                extraHeaders,
                /*enableDecompression=*/false,
                kDownloadConnectTimeoutMs,
                kDownloadReceiveTimeoutMs,
                connect,
                request,
                statusCode,
                outError)) {
            if (attempt < kMaxResumeRetries) {
                continue;
            }
            return cleanupFail(nullptr);
        }

        const std::wstring lenStr = GetHeaderString(request, WINHTTP_QUERY_CONTENT_LENGTH);
        const uint64_t contentLength = lenStr.empty() ? 0 : _wcstoui64(lenStr.c_str(), nullptr, 10);

        if (wantResume && statusCode == 206) {
            if (contentLength > kMaxDownloadBytes || totalRead + contentLength > kMaxDownloadBytes) {
                return cleanupFail(L"حجم ملف التحديث يتجاوز الحد المسموح.");
            }
            if (totalExpectedBytes == 0 && contentLength > 0) {
                totalExpectedBytes = totalRead + contentLength;
            }
        } else if (statusCode == 200) {
            if (contentLength > kMaxDownloadBytes) {
                return cleanupFail(L"حجم ملف التحديث يتجاوز الحد المسموح.");
            }
            totalExpectedBytes = contentLength;
            totalRead = 0;
            lastPercent = -1;

            const std::wstring etag = GetHeaderString(request, WINHTTP_QUERY_ETAG);
            savedETag = IsSafeHeaderValue(etag) ? etag : std::wstring{};

            if (!hasher.Reset()) {
                return cleanupFail(L"فشل التحقق من سلامة الملف (SHA-256).");
            }
            if (out.is_open()) {
                out.close();
            }
            out.open(std::filesystem::path(destPath), std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                return cleanupFail(L"تعذّر حفظ ملف التحديث المؤقت.");
            }
        } else {
            return cleanupFail(L"استجابة غير متوقعة من GitHub.");
        }

        bool readFailed = false;
        for (;;) {
            DWORD bytesRead = 0;
            if (!WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead)) {
                readFailed = true;
                break;
            }
            if (bytesRead == 0) {
                break;
            }
            if (totalRead + bytesRead > kMaxDownloadBytes) {
                return cleanupFail(L"حجم ملف التحديث يتجاوز الحد المسموح.");
            }
            if (!hasher.Update(chunk.data(), bytesRead)) {
                return cleanupFail(L"فشل التحقق من سلامة الملف (SHA-256).");
            }
            out.write(chunk.data(), bytesRead);
            if (!out.good()) {
                return cleanupFail(L"تعذّرت كتابة ملف التحديث.");
            }
            totalRead += bytesRead;
            if (onProgress && totalExpectedBytes > 0) {
                const int pct = static_cast<int>(std::min<uint64_t>(100, (totalRead * 100) / totalExpectedBytes));
                if (pct != lastPercent) {
                    lastPercent = pct;
                    onProgress(pct);
                }
            }
        }

        if (readFailed || (totalExpectedBytes > 0 && totalRead < totalExpectedBytes)) {
            if (attempt < kMaxResumeRetries) {
                out.flush();
                continue;
            }
            return cleanupFail(L"انقطع التنزيل قبل اكتماله.");
        }

        break;
    }

    out.flush();
    const bool flushOk = out.good();
    out.close();
    if (!flushOk || totalRead == 0) {
        std::filesystem::remove(destPath, ec);
        outError = flushOk ? L"ملف التحديث فارغ." : L"تعذّر حفظ ملف التحديث على القرص.";
        return false;
    }

    std::string actualSha;
    if (!hasher.FinalizeHexLower(actualSha) || !ConstantTimeEquals64(actualSha, expectedSha256Lower)) {
        std::filesystem::remove(destPath, ec);
        outError = L"فشل التحقق من سلامة الملف (SHA-256).";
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

    StreamingSha256 hasher;
    if (!hasher.Reset()) {
        return false;
    }

    std::vector<char> buf(65536);
    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            if (!hasher.Update(buf.data(), static_cast<size_t>(got))) {
                return false;
            }
        }
    }
    if (!in.eof()) {
        return false;
    }
    return hasher.FinalizeHexLower(outHexLower);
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
    WinHttpHandle session = CreateReusableSession(ua, err);
    if (!session) {
        return UpdateCheckResult{UpdateCheckStatus::Error, std::nullopt, err};
    }
    if (!HttpGetToString(session, kLatestReleaseApiUrl, L"application/vnd.github+json", kMetadataTimeoutMs, body, err)) {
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

    if (installerAsset->sizeBytes > kMaxDownloadBytes) {
        outError = L"حجم ملف التحديث يتجاوز الحد المسموح.";
        return false;
    }
    if (sumsAsset->sizeBytes > kMaxMetadataBytes) {
        outError = L"حجم بيانات الإصدار غير متوقع.";
        return false;
    }

    const std::wstring ua = L"SwiftShot/" + Utf8ToWide(_currentVersion.ToTagString());
    WinHttpHandle session = CreateReusableSession(ua, outError);
    if (!session) {
        return false;
    }

    std::string sumsText;
    if (!HttpGetToString(session, sumsAsset->downloadUrl, L"text/plain", kMetadataTimeoutMs, sumsText, outError)) {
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

    if (!HttpDownloadToFile(session, installerAsset->downloadUrl, destPath, expectedSha, onProgress, outError)) {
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
    return ComputeFileSha256Hex(filePath, actualSha) && ConstantTimeEquals64(actualSha, expectedShaHexLower);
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
