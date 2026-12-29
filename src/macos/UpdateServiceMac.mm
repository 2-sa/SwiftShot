#include "macos/UpdateServiceMac.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <CommonCrypto/CommonDigest.h>
#include <crt_externs.h>
#include <dispatch/dispatch.h>

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef SWIFTSHOT_VERSION_STR
#define SWIFTSHOT_VERSION_STR "0.0.0"
#endif

namespace swiftshot {

namespace update_detail {

constexpr const char* kLatestReleaseApiUrl =
    "https://api.github.com/repos/2-sa/SwiftShot/releases/latest";
static_assert(
    std::string_view(kLatestReleaseApiUrl)
        == std::string_view(UpdateServiceMac::LatestReleaseApiUrl),
    "LatestReleaseApiUrl must match kLatestReleaseApiUrl");

constexpr int kMaxRedirects = 5;
constexpr uint64_t kMaxManifestBytes = 2ULL * 1024 * 1024;   // 2 MB
constexpr uint64_t kMaxChecksumsBytes = 256ULL * 1024;       // 256 KB
constexpr uint64_t kMaxDmgBytes = 100ULL * 1024 * 1024;      // 100 MB
constexpr size_t kIoChunkBytes = 64 * 1024;

// Static shell literal — zero path interpolation; paths arrive exclusively via "$1".."$5".
constexpr const char* kSwapScript =
    "pid=\"$1\"\n"
    "target=\"$2\"\n"
    "staged=\"$3\"\n"
    "tmpdir=\"$4\"\n"
    "old=\"$5\"\n"
    "i=0\n"
    "while [ \"$i\" -lt 150 ] && kill -0 \"$pid\" 2>/dev/null; do\n"
    "    /bin/sleep 0.1\n"
    "    i=$((i + 1))\n"
    "done\n"
    "if [ ! -d \"$staged\" ]; then\n"
    "    /bin/rm -rf -- \"$tmpdir\"\n"
    "    exit 1\n"
    "fi\n"
    "if [ -e \"$old\" ] || [ -L \"$old\" ]; then\n"
    "    /bin/rm -rf -- \"$old\" || { /bin/rm -rf -- \"$staged\" \"$tmpdir\"; exit 1; }\n"
    "fi\n"
    "/bin/mv -- \"$target\" \"$old\" && /bin/mv -- \"$staged\" \"$target\" || {\n"
    "    if [ -d \"$old\" ] && [ ! -d \"$target\" ]; then\n"
    "        /bin/mv -- \"$old\" \"$target\"\n"
    "    fi\n"
    "    /bin/rm -rf -- \"$staged\" \"$tmpdir\"\n"
    "    exit 1\n"
    "}\n"
    "/bin/rm -rf -- \"$old\" \"$tmpdir\"\n"
    "/usr/bin/open -a \"$target\"\n";

struct SessionOutcome {
    bool ok = false;
    std::string body;
    std::string errorMessageUtf8;
};

struct TempDirGuard {
    std::filesystem::path path;
    bool ownershipTransferred = false;

    ~TempDirGuard() {
        if (!ownershipTransferred && !path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }

    TempDirGuard() = default;
    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;
};

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i]))
            != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool IsLowerHexChar(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

NSString* NsStringFromUtf8(std::string_view utf8) {
    if (utf8.empty()) {
        return @"";
    }
    NSString* str = [[NSString alloc] initWithBytes:utf8.data()
                                             length:utf8.size()
                                           encoding:NSUTF8StringEncoding];
    return str != nil ? str : @"";
}

std::string Utf8FromNsString(NSString* str) {
    if (str == nil) {
        return {};
    }
    const char* raw = [str UTF8String];
    return raw != nullptr ? std::string(raw) : std::string{};
}

// Validate BOTH the raw URL string and NSURL's parsed components against the GitHub host allowlist
// to prevent parser differentials across URL authority/scheme/port edge cases.
bool IsAllowedNsUrl(NSURL* url) {
    if (url == nil) {
        return false;
    }
    if (url.user != nil || url.password != nil) {
        return false;
    }
    NSString* abs = url.absoluteString;
    if (abs == nil || abs.length == 0) {
        return false;
    }
    const std::string utf8 = Utf8FromNsString(abs);
    if (utf8.empty()) {
        return false;
    }
    for (unsigned char ch : utf8) {
        if (ch < 0x20 || ch == 0x7F) {
            return false;
        }
    }
    if (!GitHubReleaseParser::IsAllowedGitHubHost(utf8)) {
        return false;
    }
    NSString* scheme = url.scheme;
    NSString* host = url.host;
    if (scheme == nil || host == nil) {
        return false;
    }
    if ([scheme caseInsensitiveCompare:@"https"] != NSOrderedSame) {
        return false;
    }
    NSNumber* port = url.port;
    if (port != nil && [port integerValue] != 443) {
        return false;
    }
    const std::string canonicalHostUrl = "https://" + Utf8FromNsString(host) + "/";
    return GitHubReleaseParser::IsAllowedGitHubHost(canonicalHostUrl);
}

const ReleaseAssetInfo* FindAsset(const UpdateReleaseInfo& release, const char* name) noexcept {
    const std::string_view target(name);
    for (const auto& asset : release.assets) {
        if (EqualsIgnoreCaseAscii(asset.name, target)) {
            return &asset;
        }
    }
    return nullptr;
}

NSURLSessionConfiguration* CreateHardenedSessionConfig() {
    NSURLSessionConfiguration* cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.TLSMinimumSupportedProtocolVersion = tls_protocol_version_TLSv12;
    cfg.timeoutIntervalForRequest = 15.0;
    cfg.timeoutIntervalForResource = 120.0;
    cfg.URLCache = nil;
    cfg.HTTPCookieStorage = nil;
    cfg.URLCredentialStorage = nil;
    cfg.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
    cfg.HTTPShouldSetCookies = NO;
    cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    return cfg;
}

NSMutableURLRequest* CreateHardenedRequest(
    const std::string& urlUtf8,
    const SemVer& version,
    const char* acceptHeader) {
    if (!GitHubReleaseParser::IsAllowedGitHubHost(urlUtf8)) {
        return nil;
    }
    NSString* urlStr = NsStringFromUtf8(urlUtf8);
    NSURL* url = [NSURL URLWithString:urlStr];
    if (!IsAllowedNsUrl(url)) {
        return nil;
    }

    NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:url
                                                       cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                   timeoutInterval:15.0];
    if (req == nil) {
        return nil;
    }
    req.HTTPMethod = @"GET";
    const std::string ua = "SwiftShot/" + version.ToTagString() + " (macOS; arm64)";
    [req setValue:NsStringFromUtf8(ua) forHTTPHeaderField:@"User-Agent"];
    if (acceptHeader != nullptr && acceptHeader[0] != '\0') {
        [req setValue:NsStringFromUtf8(acceptHeader) forHTTPHeaderField:@"Accept"];
    }
    return req;
}

bool CreatePrivateTempDir(std::filesystem::path& outPath) {
    outPath.clear();
    NSString* baseTmp = NSTemporaryDirectory();
    if (baseTmp == nil || baseTmp.length == 0) {
        return false;
    }
    const std::filesystem::path tmplPath =
        std::filesystem::path(Utf8FromNsString(baseTmp)) / "SwiftShotUpdate-XXXXXX";
    const std::string tmplStr = tmplPath.string();
    std::vector<char> mutableTmpl(tmplStr.begin(), tmplStr.end());
    mutableTmpl.push_back('\0');

    char* created = ::mkdtemp(mutableTmpl.data());
    if (created == nullptr) {
        return false;
    }

    struct stat st{};
    if (::lstat(created, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::geteuid()) {
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(created), ec);
        return false;
    }
    if (::chmod(created, 0700) != 0) {
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(created), ec);
        return false;
    }

    outPath = std::filesystem::path(created);
    return true;
}

bool InitDevNullFileActions(posix_spawn_file_actions_t& actions) {
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        return false;
    }
    const int inRc = ::posix_spawn_file_actions_addopen(
        &actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    const int outRc = ::posix_spawn_file_actions_addopen(
        &actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    const int errRc = ::posix_spawn_file_actions_addopen(
        &actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    if (inRc != 0 || outRc != 0 || errRc != 0) {
        ::posix_spawn_file_actions_destroy(&actions);
        return false;
    }
    return true;
}

char* const* CurrentEnvp(char* emptyFallback[1]) {
    char*** envPtr = _NSGetEnviron();
    if (envPtr != nullptr && *envPtr != nullptr) {
        return *envPtr;
    }
    emptyFallback[0] = nullptr;
    return emptyFallback;
}

bool RunProcessSync(
    const char* executable,
    const std::vector<std::string>& args,
    int& outExitCode) {
    outExitCode = -1;
    if (executable == nullptr || executable[0] == '\0') {
        return false;
    }

    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(executable));
    for (const auto& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    if (!InitDevNullFileActions(actions)) {
        return false;
    }

    char* emptyFallback[1] = {nullptr};
    pid_t pid = -1;
    const int spawnErr = ::posix_spawn(
        &pid, executable, &actions, nullptr, argv.data(), CurrentEnvp(emptyFallback));
    ::posix_spawn_file_actions_destroy(&actions);
    if (spawnErr != 0 || pid <= 0) {
        return false;
    }

    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    if (waited != pid || !WIFEXITED(status)) {
        return false;
    }
    outExitCode = WEXITSTATUS(status);
    return true;
}

bool SpawnDetachedSwapHelper(
    pid_t selfPid,
    const std::filesystem::path& targetApp,
    const std::filesystem::path& stagedApp,
    const std::filesystem::path& tempDir,
    const std::filesystem::path& oldApp) {
    const std::string pidStr = std::to_string(static_cast<long long>(selfPid));
    const std::string targetStr = targetApp.string();
    const std::string stagedStr = stagedApp.string();
    const std::string tempStr = tempDir.string();
    const std::string oldStr = oldApp.string();

    char* const argv[] = {
        const_cast<char*>("/bin/sh"),
        const_cast<char*>("-c"),
        const_cast<char*>(kSwapScript),
        const_cast<char*>("swiftshot-updater"),
        const_cast<char*>(pidStr.c_str()),
        const_cast<char*>(targetStr.c_str()),
        const_cast<char*>(stagedStr.c_str()),
        const_cast<char*>(tempStr.c_str()),
        const_cast<char*>(oldStr.c_str()),
        nullptr,
    };

    posix_spawn_file_actions_t actions;
    if (!InitDevNullFileActions(actions)) {
        return false;
    }

    posix_spawnattr_t attr;
    if (::posix_spawnattr_init(&attr) != 0) {
        ::posix_spawn_file_actions_destroy(&actions);
        return false;
    }
    const int flagsRc = ::posix_spawnattr_setflags(
        &attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT);
    const int pgrpRc = ::posix_spawnattr_setpgroup(&attr, 0);
    if (flagsRc != 0 || pgrpRc != 0) {
        ::posix_spawnattr_destroy(&attr);
        ::posix_spawn_file_actions_destroy(&actions);
        return false;
    }

    char* emptyFallback[1] = {nullptr};
    pid_t childPid = -1;
    const int spawnErr = ::posix_spawn(
        &childPid, "/bin/sh", &actions, &attr, argv, CurrentEnvp(emptyFallback));
    ::posix_spawnattr_destroy(&attr);
    ::posix_spawn_file_actions_destroy(&actions);
    return spawnErr == 0 && childPid > 0;
}

struct MountGuard {
    std::filesystem::path mountDir;
    bool mounted = false;

    ~MountGuard() {
        (void)Detach();
    }

    bool Detach() {
        if (!mounted || mountDir.empty()) {
            return true;
        }
        int rc = -1;
        if (RunProcessSync("/usr/bin/hdiutil", {"detach", mountDir.string()}, rc) && rc == 0) {
            mounted = false;
            return true;
        }
        for (int attempt = 0; attempt < 3; ++attempt) {
            ::usleep(200000);
            if (RunProcessSync("/usr/bin/hdiutil", {"detach", "-force", mountDir.string()}, rc)
                && rc == 0) {
                mounted = false;
                return true;
            }
        }
        mounted = false;
        return false;
    }
};

bool IsRegularNonSymlinkFile(const std::filesystem::path& path, bool requireNonEmpty) {
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    return !requireNonEmpty || st.st_size > 0;
}

bool IsExecutableNonSymlinkFile(const std::filesystem::path& path) {
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    return st.st_size > 0 && (st.st_mode & 0111) != 0;
}

bool IsRealDirectory(const std::filesystem::path& path) {
    struct stat st{};
    return ::lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool IsWritableAppBundle(const std::string& bundlePathUtf8, std::filesystem::path& outTargetApp) {
    outTargetApp.clear();
    if (bundlePathUtf8.empty()) {
        return false;
    }
    if (bundlePathUtf8.find("/AppTranslocation/") != std::string::npos) {
        return false;
    }
    constexpr std::string_view kExpectedSuffix = "/SwiftShot.app";
    if (bundlePathUtf8.size() < kExpectedSuffix.size()
        || std::string_view(bundlePathUtf8).substr(bundlePathUtf8.size() - kExpectedSuffix.size())
            != kExpectedSuffix) {
        return false;
    }

    const std::filesystem::path targetApp(bundlePathUtf8);
    if (!targetApp.is_absolute() || !IsRealDirectory(targetApp)) {
        return false;
    }
    const std::filesystem::path parentDir = targetApp.parent_path();
    if (parentDir.empty() || parentDir == targetApp) {
        return false;
    }
    if (::access(parentDir.c_str(), W_OK | X_OK) != 0) {
        return false;
    }

    outTargetApp = targetApp;
    return true;
}

bool WriteAllBytes(int fd, const char* data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        const ssize_t written = ::write(fd, data + offset, len - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (written == 0) {
            return false;
        }
        offset += static_cast<size_t>(written);
    }
    return true;
}

bool CopyVerifiedDmgToDownloads(
    const std::filesystem::path& sourceDmg,
    std::filesystem::path& outSavedPath) {
    outSavedPath.clear();
    NSArray<NSString*>* dirs =
        NSSearchPathForDirectoriesInDomains(NSDownloadsDirectory, NSUserDomainMask, YES);
    if (dirs == nil || dirs.count == 0 || dirs.firstObject.length == 0) {
        return false;
    }
    const std::filesystem::path downloadsDir(Utf8FromNsString(dirs.firstObject));
    if (!downloadsDir.is_absolute()) {
        return false;
    }

    const int srcFd = ::open(sourceDmg.c_str(), O_RDONLY | O_NOFOLLOW);
    if (srcFd < 0) {
        return false;
    }
    struct stat srcSt{};
    if (::fstat(srcFd, &srcSt) != 0 || !S_ISREG(srcSt.st_mode) || srcSt.st_size <= 0) {
        ::close(srcFd);
        return false;
    }

    int dstFd = -1;
    std::filesystem::path candidate;
    for (int index = 1; index <= 999; ++index) {
        const std::string filename = (index == 1)
            ? std::string(UpdateServiceMac::DmgAssetName)
            : ("SwiftShot-macOS-arm64-" + std::to_string(index) + ".dmg");
        candidate = downloadsDir / filename;
        dstFd = ::open(candidate.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0644);
        if (dstFd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            ::close(srcFd);
            return false;
        }
    }
    if (dstFd < 0) {
        ::close(srcFd);
        return false;
    }

    std::array<char, kIoChunkBytes> buf{};
    bool copyOk = true;
    for (;;) {
        const ssize_t got = ::read(srcFd, buf.data(), buf.size());
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            copyOk = false;
            break;
        }
        if (got == 0) {
            break;
        }
        if (!WriteAllBytes(dstFd, buf.data(), static_cast<size_t>(got))) {
            copyOk = false;
            break;
        }
    }

    const int closeDstRc = ::close(dstFd);
    ::close(srcFd);
    if (!copyOk || closeDstRc != 0) {
        ::unlink(candidate.c_str());
        return false;
    }

    outSavedPath = std::move(candidate);
    return true;
}

void ReportProgressOnMain(const std::function<void(int)>& onProgress, int percent) {
    if (!onProgress) {
        return;
    }
    const int clamped = std::clamp(percent, 0, 100);
    std::function<void(int)> callbackCopy = onProgress;
    dispatch_async(dispatch_get_main_queue(), ^{
        callbackCopy(clamped);
    });
}

void ReportDoneOnMain(
    const std::function<void(bool, std::string)>& onDone,
    bool willRelaunch,
    std::string messageUtf8) {
    if (!onDone) {
        return;
    }
    std::function<void(bool, std::string)> callbackCopy = onDone;
    std::string msgCopy = std::move(messageUtf8);
    dispatch_async(dispatch_get_main_queue(), ^{
        callbackCopy(willRelaunch, msgCopy);
    });
}

} // namespace update_detail

} // namespace swiftshot

@interface SwiftShotUpdateSessionDelegate : NSObject <NSURLSessionDataDelegate, NSURLSessionDownloadDelegate>
@end

@implementation SwiftShotUpdateSessionDelegate {
    uint64_t _maxBytes;
    BOOL _isDownloadMode;
    NSMutableData* _receivedData;
    NSString* _destinationPath;
    BOOL _movedToDestination;
    BOOL _redirectRejected;
    BOOL _tooManyRedirects;
    BOOL _sizeExceeded;
    BOOL _emptyDownload;
    BOOL _badStatusCode;
    BOOL _badResponseHost;
    BOOL _moveFailed;
    int _redirectCount;
    int _lastProgressPct;
    BOOL _completed;
    std::function<void(int)> _progressFn;
    std::function<void(swiftshot::update_detail::SessionOutcome)> _completionFn;
}

- (instancetype)initWithMaxBytes:(uint64_t)maxBytes
                  isDownloadMode:(BOOL)isDownloadMode
                 destinationPath:(NSString*)destinationPath
                      onProgress:(std::function<void(int)>)onProgress
                    onCompletion:(std::function<void(swiftshot::update_detail::SessionOutcome)>)onCompletion {
    self = [super init];
    if (self != nil) {
        _maxBytes = maxBytes;
        _isDownloadMode = isDownloadMode;
        _receivedData = isDownloadMode ? nil : [[NSMutableData alloc] init];
        _destinationPath = [destinationPath copy];
        _lastProgressPct = -1;
        _progressFn = std::move(onProgress);
        _completionFn = std::move(onCompletion);
    }
    return self;
}

- (std::string)errorMessageForFlagsOrError:(NSError*)error {
    if (_redirectRejected) {
        return "وجهة إعادة التوجيه غير موثوقة.";
    }
    if (_tooManyRedirects) {
        return "تجاوز عدد عمليات إعادة التوجيه المسموح.";
    }
    if (_sizeExceeded) {
        return "حجم ملف التحديث يتجاوز الحد المسموح.";
    }
    if (_emptyDownload) {
        return "ملف التحديث فارغ أو تعذّر تنزيله.";
    }
    if (_badResponseHost) {
        return "رابط التحديث غير موثوق.";
    }
    if (_badStatusCode) {
        return "استجابة غير متوقعة من خادم التحديثات.";
    }
    if (_moveFailed) {
        return "تعذّر حفظ ملف التحديث المؤقت.";
    }
    if (error != nil) {
        return "تعذّر الاتصال بخادم التحديثات.";
    }
    return "تعذّر إتمام تنزيل التحديث.";
}

- (void)detachCallbacks {
    _completed = YES;
    _completionFn = nullptr;
    _progressFn = nullptr;
    _receivedData = nil;
}

- (void)finishWithOutcome:(swiftshot::update_detail::SessionOutcome)outcome
                  session:(NSURLSession*)session {
    if (_completed) {
        return;
    }
    _completed = YES;
    auto completion = std::move(_completionFn);
    _completionFn = nullptr;
    _progressFn = nullptr;
    _receivedData = nil;
    if (session != nil) {
        [session finishTasksAndInvalidate];
    }
    if (completion) {
        completion(std::move(outcome));
    }
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest* _Nullable))completionHandler {
    (void)session;
    (void)response;

    if (_redirectCount >= swiftshot::update_detail::kMaxRedirects) {
        _tooManyRedirects = YES;
        completionHandler(nil);
        [task cancel];
        return;
    }

    if (request == nil || !swiftshot::update_detail::IsAllowedNsUrl(request.URL)) {
        _redirectRejected = YES;
        completionHandler(nil);
        [task cancel];
        return;
    }

    ++_redirectCount;
    completionHandler(request);
}

- (void)URLSession:(NSURLSession*)session
              dataTask:(NSURLSessionDataTask*)dataTask
    didReceiveResponse:(NSURLResponse*)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    (void)session;
    (void)dataTask;

    if (![response isKindOfClass:[NSHTTPURLResponse class]]) {
        _badStatusCode = YES;
        completionHandler(NSURLSessionResponseCancel);
        return;
    }

    NSHTTPURLResponse* http = static_cast<NSHTTPURLResponse*>(response);
    if (!swiftshot::update_detail::IsAllowedNsUrl(http.URL)) {
        _badResponseHost = YES;
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    if (http.statusCode != 200) {
        _badStatusCode = YES;
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    if (http.expectedContentLength > 0
        && static_cast<uint64_t>(http.expectedContentLength) > _maxBytes) {
        _sizeExceeded = YES;
        completionHandler(NSURLSessionResponseCancel);
        return;
    }
    completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session
          dataTask:(NSURLSessionDataTask*)dataTask
    didReceiveData:(NSData*)data {
    (void)session;
    if (_isDownloadMode || data == nil || data.length == 0) {
        return;
    }
    const uint64_t incoming = static_cast<uint64_t>(data.length);
    const uint64_t current = static_cast<uint64_t>(_receivedData.length);
    if (incoming > _maxBytes || current > _maxBytes - incoming) {
        _sizeExceeded = YES;
        [dataTask cancel];
        return;
    }
    [_receivedData appendData:data];
}

- (void)URLSession:(NSURLSession*)session
                 downloadTask:(NSURLSessionDownloadTask*)downloadTask
                 didWriteData:(int64_t)bytesWritten
            totalBytesWritten:(int64_t)totalBytesWritten
    totalBytesExpectedToWrite:(int64_t)totalBytesExpectedToWrite {
    (void)session;
    (void)bytesWritten;

    if (downloadTask.response != nil) {
        if (![downloadTask.response isKindOfClass:[NSHTTPURLResponse class]]) {
            _badStatusCode = YES;
            [downloadTask cancel];
            return;
        }
        NSHTTPURLResponse* http = static_cast<NSHTTPURLResponse*>(downloadTask.response);
        if (!swiftshot::update_detail::IsAllowedNsUrl(http.URL)) {
            _badResponseHost = YES;
            [downloadTask cancel];
            return;
        }
        if (http.statusCode != 200) {
            _badStatusCode = YES;
            [downloadTask cancel];
            return;
        }
    }

    if (totalBytesWritten < 0 || static_cast<uint64_t>(totalBytesWritten) > _maxBytes) {
        _sizeExceeded = YES;
        [downloadTask cancel];
        return;
    }
    if (totalBytesExpectedToWrite > 0
        && static_cast<uint64_t>(totalBytesExpectedToWrite) > _maxBytes) {
        _sizeExceeded = YES;
        [downloadTask cancel];
        return;
    }

    if (_progressFn && totalBytesExpectedToWrite > 0) {
        const double ratio =
            static_cast<double>(totalBytesWritten) / static_cast<double>(totalBytesExpectedToWrite);
        const int pct = std::clamp(static_cast<int>(ratio * 95.0), 0, 95);
        if (pct > _lastProgressPct) {
            _lastProgressPct = pct;
            swiftshot::update_detail::ReportProgressOnMain(_progressFn, pct);
        }
    }
}

- (void)URLSession:(NSURLSession*)session
                 downloadTask:(NSURLSessionDownloadTask*)downloadTask
    didFinishDownloadingToURL:(NSURL*)location {
    (void)session;

    if (_redirectRejected || _tooManyRedirects || _sizeExceeded || _emptyDownload
        || _badStatusCode || _badResponseHost) {
        return;
    }

    if (![downloadTask.response isKindOfClass:[NSHTTPURLResponse class]]) {
        _badStatusCode = YES;
        return;
    }
    NSHTTPURLResponse* http = static_cast<NSHTTPURLResponse*>(downloadTask.response);
    if (!swiftshot::update_detail::IsAllowedNsUrl(http.URL)) {
        _badResponseHost = YES;
        return;
    }
    if (http.statusCode != 200) {
        _badStatusCode = YES;
        return;
    }

    if (location == nil || !location.isFileURL || _destinationPath == nil
        || _destinationPath.length == 0) {
        _moveFailed = YES;
        return;
    }

    const std::string srcUtf8 = swiftshot::update_detail::Utf8FromNsString(location.path);
    struct stat st{};
    if (srcUtf8.empty() || ::lstat(srcUtf8.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        _moveFailed = YES;
        return;
    }
    if (st.st_size <= 0) {
        _emptyDownload = YES;
        return;
    }
    if (static_cast<uint64_t>(st.st_size) > _maxBytes) {
        _sizeExceeded = YES;
        return;
    }

    NSFileManager* fm = [NSFileManager defaultManager];
    NSURL* destUrl = [NSURL fileURLWithPath:_destinationPath];
    if (destUrl == nil) {
        _moveFailed = YES;
        return;
    }
    [fm removeItemAtURL:destUrl error:nil];

    NSError* moveErr = nil;
    if (![fm moveItemAtURL:location toURL:destUrl error:&moveErr]) {
        _moveFailed = YES;
        return;
    }

    const std::string dstUtf8 = swiftshot::update_detail::Utf8FromNsString(_destinationPath);
    if (dstUtf8.empty() || ::chmod(dstUtf8.c_str(), 0600) != 0) {
        if (!dstUtf8.empty()) {
            ::unlink(dstUtf8.c_str());
        }
        _moveFailed = YES;
        return;
    }

    _movedToDestination = YES;
}

- (void)URLSession:(NSURLSession*)session
                    task:(NSURLSessionTask*)task
    didCompleteWithError:(NSError*)error {
    swiftshot::update_detail::SessionOutcome outcome;

    if (error != nil || _redirectRejected || _tooManyRedirects || _sizeExceeded || _emptyDownload
        || _badStatusCode || _badResponseHost || _moveFailed) {
        outcome.ok = false;
        outcome.errorMessageUtf8 = [self errorMessageForFlagsOrError:error];
        [self finishWithOutcome:std::move(outcome) session:session];
        return;
    }

    if (![task.response isKindOfClass:[NSHTTPURLResponse class]]) {
        outcome.ok = false;
        outcome.errorMessageUtf8 = "استجابة غير متوقعة من خادم التحديثات.";
        [self finishWithOutcome:std::move(outcome) session:session];
        return;
    }

    NSHTTPURLResponse* http = static_cast<NSHTTPURLResponse*>(task.response);
    if (!swiftshot::update_detail::IsAllowedNsUrl(http.URL)) {
        outcome.ok = false;
        outcome.errorMessageUtf8 = "رابط التحديث غير موثوق.";
        [self finishWithOutcome:std::move(outcome) session:session];
        return;
    }
    if (http.statusCode != 200) {
        outcome.ok = false;
        outcome.errorMessageUtf8 = "استجابة غير متوقعة من خادم التحديثات.";
        [self finishWithOutcome:std::move(outcome) session:session];
        return;
    }

    if (_isDownloadMode) {
        if (!_movedToDestination) {
            outcome.ok = false;
            outcome.errorMessageUtf8 = "تعذّر حفظ ملف التحديث المؤقت.";
            [self finishWithOutcome:std::move(outcome) session:session];
            return;
        }
        outcome.ok = true;
        [self finishWithOutcome:std::move(outcome) session:session];
        return;
    }

    if (_receivedData != nil && _receivedData.length > 0) {
        const char* bytes = static_cast<const char*>(_receivedData.bytes);
        outcome.body.assign(bytes, static_cast<size_t>(_receivedData.length));
    }
    outcome.ok = true;
    [self finishWithOutcome:std::move(outcome) session:session];
}

- (void)URLSession:(NSURLSession*)session
    didBecomeInvalidWithError:(NSError*)error {
    (void)session;
    if (_completed) {
        return;
    }
    swiftshot::update_detail::SessionOutcome outcome;
    outcome.ok = false;
    outcome.errorMessageUtf8 = [self errorMessageForFlagsOrError:error];
    [self finishWithOutcome:std::move(outcome) session:nil];
}

@end

namespace swiftshot {

namespace {

bool StartDataRequest(
    const std::string& urlUtf8,
    const SemVer& currentVersion,
    const char* acceptHeader,
    uint64_t maxBytes,
    std::function<void(update_detail::SessionOutcome)> onCompletion) {
    NSMutableURLRequest* req =
        update_detail::CreateHardenedRequest(urlUtf8, currentVersion, acceptHeader);
    if (req == nil) {
        return false;
    }

    NSOperationQueue* delegateQueue = [[NSOperationQueue alloc] init];
    delegateQueue.maxConcurrentOperationCount = 1;
    delegateQueue.qualityOfService = NSQualityOfServiceUserInitiated;

    SwiftShotUpdateSessionDelegate* delegate =
        [[SwiftShotUpdateSessionDelegate alloc] initWithMaxBytes:maxBytes
                                                  isDownloadMode:NO
                                                 destinationPath:nil
                                                      onProgress:nullptr
                                                    onCompletion:std::move(onCompletion)];
    NSURLSession* session =
        [NSURLSession sessionWithConfiguration:update_detail::CreateHardenedSessionConfig()
                                      delegate:delegate
                                 delegateQueue:delegateQueue];
    if (session == nil) {
        return false;
    }

    NSURLSessionDataTask* task = [session dataTaskWithRequest:req];
    if (task == nil) {
        [delegate detachCallbacks];
        [session finishTasksAndInvalidate];
        return false;
    }
    [task resume];
    return true;
}

bool StartDownloadRequest(
    const std::string& urlUtf8,
    const SemVer& currentVersion,
    uint64_t maxBytes,
    const std::filesystem::path& destinationPath,
    std::function<void(int)> onProgress,
    std::function<void(update_detail::SessionOutcome)> onCompletion) {
    NSMutableURLRequest* req =
        update_detail::CreateHardenedRequest(urlUtf8, currentVersion, "application/octet-stream");
    if (req == nil) {
        return false;
    }

    NSOperationQueue* delegateQueue = [[NSOperationQueue alloc] init];
    delegateQueue.maxConcurrentOperationCount = 1;
    delegateQueue.qualityOfService = NSQualityOfServiceUserInitiated;

    NSString* destNs = update_detail::NsStringFromUtf8(destinationPath.string());
    SwiftShotUpdateSessionDelegate* delegate =
        [[SwiftShotUpdateSessionDelegate alloc] initWithMaxBytes:maxBytes
                                                  isDownloadMode:YES
                                                 destinationPath:destNs
                                                      onProgress:std::move(onProgress)
                                                    onCompletion:std::move(onCompletion)];
    NSURLSession* session =
        [NSURLSession sessionWithConfiguration:update_detail::CreateHardenedSessionConfig()
                                      delegate:delegate
                                 delegateQueue:delegateQueue];
    if (session == nil) {
        return false;
    }

    NSURLSessionDownloadTask* task = [session downloadTaskWithRequest:req];
    if (task == nil) {
        [delegate detachCallbacks];
        [session finishTasksAndInvalidate];
        return false;
    }
    [task resume];
    return true;
}

void VerifyAndInstallOnBackground(
    const std::shared_ptr<update_detail::TempDirGuard>& tempGuard,
    const std::filesystem::path& dmgPath,
    const std::string& expectedHex,
    const std::function<void(int)>& onProgress,
    const std::function<void(bool, std::string)>& onDone) {
    update_detail::ReportProgressOnMain(onProgress, 98);

    if (!UpdateServiceMac::VerifyFileSha256(dmgPath, expectedHex)) {
        update_detail::ReportDoneOnMain(
            onDone, false, "تعذّر التحقق من سلامة ملف التحديث (SHA-256).");
        return;
    }

    update_detail::ReportProgressOnMain(onProgress, 100);

    NSString* bundlePathNs = [[NSBundle mainBundle] bundlePath];
    const std::string bundlePathUtf8 = update_detail::Utf8FromNsString(bundlePathNs);
    std::filesystem::path targetApp;

    if (update_detail::IsWritableAppBundle(bundlePathUtf8, targetApp)) {
        // Re-verify right before mounting to eliminate TOCTOU window.
        if (!UpdateServiceMac::VerifyFileSha256(dmgPath, expectedHex)) {
            update_detail::ReportDoneOnMain(
                onDone, false, "تعذّر التحقق من سلامة ملف التحديث (SHA-256).");
            return;
        }

        const std::filesystem::path mountDir = tempGuard->path / "mnt";
        if (::mkdir(mountDir.c_str(), 0700) != 0) {
            update_detail::ReportDoneOnMain(onDone, false, "تعذّر تجهيز مسار فتح حزمة التحديث.");
            return;
        }

        update_detail::MountGuard mountGuard;
        mountGuard.mountDir = mountDir;

        int attachRc = -1;
        if (!update_detail::RunProcessSync(
                "/usr/bin/hdiutil",
                {"attach",
                 "-nobrowse",
                 "-readonly",
                 "-noautoopen",
                 "-mountpoint",
                 mountDir.string(),
                 dmgPath.string()},
                attachRc)
            || attachRc != 0) {
            update_detail::ReportDoneOnMain(onDone, false, "تعذّر فتح حزمة التحديث (DMG).");
            return;
        }
        mountGuard.mounted = true;

        const std::filesystem::path mountedApp = mountDir / "SwiftShot.app";
        const std::filesystem::path mountedExe = mountedApp / "Contents" / "MacOS" / "SwiftShot";
        const std::filesystem::path mountedPlist = mountedApp / "Contents" / "Info.plist";
        if (!update_detail::IsRealDirectory(mountedApp)
            || !update_detail::IsRegularNonSymlinkFile(mountedExe, true)
            || !update_detail::IsRegularNonSymlinkFile(mountedPlist, true)) {
            update_detail::ReportDoneOnMain(
                onDone, false, "حزمة التحديث غير مكتملة أو غير صالحة.");
            return;
        }

        constexpr char kHexDigits[] = "0123456789abcdef";
        const uint32_t nonce = ::arc4random();
        std::string randHex(8, '0');
        for (size_t i = 0; i < 8; ++i) {
            randHex[7 - i] = kHexDigits[(nonce >> (i * 4)) & 0x0Fu];
        }
        const pid_t selfPid = ::getpid();
        const std::string uniqueSuffix =
            std::to_string(static_cast<long long>(selfPid)) + "." + randHex;
        const std::filesystem::path parentDir = targetApp.parent_path();
        const std::filesystem::path stagedApp = parentDir / (".SwiftShot.app.new." + uniqueSuffix);
        const std::filesystem::path oldApp = parentDir / (".SwiftShot.app.old." + uniqueSuffix);

        struct stat existingSt{};
        const bool stagedExistsOrErr =
            (::lstat(stagedApp.c_str(), &existingSt) == 0) || (errno != ENOENT);
        const bool oldExistsOrErr =
            (::lstat(oldApp.c_str(), &existingSt) == 0) || (errno != ENOENT);
        if (stagedExistsOrErr || oldExistsOrErr) {
            update_detail::ReportDoneOnMain(
                onDone, false, "تعذّر تجهيز مسار فريد لتثبيت التحديث.");
            return;
        }

        update_detail::TempDirGuard stagedGuard;
        stagedGuard.path = stagedApp;

        int dittoRc = -1;
        if (!update_detail::RunProcessSync(
                "/usr/bin/ditto", {mountedApp.string(), stagedApp.string()}, dittoRc)
            || dittoRc != 0) {
            update_detail::ReportDoneOnMain(onDone, false, "تعذّر نسخ ملفات التحديث.");
            return;
        }

        const std::filesystem::path stagedExe = stagedApp / "Contents" / "MacOS" / "SwiftShot";
        if (!update_detail::IsRealDirectory(stagedApp)
            || !update_detail::IsExecutableNonSymlinkFile(stagedExe)) {
            update_detail::ReportDoneOnMain(onDone, false, "تعذّر تجهيز نسخة التحديث.");
            return;
        }

        if (!mountGuard.Detach()) {
            // Keep tempDir intact while the disk image mountpoint is still busy;
            // stagedGuard still cleans up stagedApp on return.
            tempGuard->ownershipTransferred = true;
            update_detail::ReportDoneOnMain(
                onDone, false, "تعذّر فصل حزمة التحديث المؤقتة قبل الاستبدال.");
            return;
        }

        if (!update_detail::IsRealDirectory(targetApp)) {
            update_detail::ReportDoneOnMain(
                onDone, false, "تعذّر العثور على مجلد التطبيق الحالي للاستبدال.");
            return;
        }

        if (!update_detail::SpawnDetachedSwapHelper(
                selfPid, targetApp, stagedApp, tempGuard->path, oldApp)) {
            update_detail::ReportDoneOnMain(onDone, false, "تعذّر تشغيل أداة استبدال التطبيق.");
            return;
        }

        stagedGuard.ownershipTransferred = true;
        tempGuard->ownershipTransferred = true;
        update_detail::ReportDoneOnMain(
            onDone,
            true,
            "أُعدّ التحديث وسيُعاد تشغيل SwiftShot الآن. قد يطلب macOS إعادة تفعيل صلاحية تسجيل الشاشة.");
        return;
    }

    // Read-only / AppTranslocation / non-writable install fallback: save verified DMG and open it.
    if (!UpdateServiceMac::VerifyFileSha256(dmgPath, expectedHex)) {
        update_detail::ReportDoneOnMain(
            onDone, false, "تعذّر التحقق من سلامة ملف التحديث (SHA-256).");
        return;
    }

    std::filesystem::path savedDmgPath;
    const bool savedToDownloads =
        update_detail::CopyVerifiedDmgToDownloads(dmgPath, savedDmgPath);
    const std::filesystem::path pathToOpen = savedToDownloads ? savedDmgPath : dmgPath;
    NSString* openPathNs = update_detail::NsStringFromUtf8(pathToOpen.string());
    if (openPathNs == nil || openPathNs.length == 0) {
        update_detail::ReportDoneOnMain(
            onDone,
            false,
            savedToDownloads
                ? "حُفظ ملف التحديث في التنزيلات لكن تعذّر فتحه تلقائيًا."
                : "تعذّر فتح ملف التحديث.");
        return;
    }

    std::shared_ptr<update_detail::TempDirGuard> tempGuardCopy = tempGuard;
    std::function<void(bool, std::string)> onDoneCopy = onDone;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSURL* fileUrl = [NSURL fileURLWithPath:openPathNs];
        const BOOL opened = fileUrl != nil && [[NSWorkspace sharedWorkspace] openURL:fileUrl];
        if (opened) {
            if (!savedToDownloads) {
                // Keep tempDir alive while Finder mounts the verified DMG directly from tempDir.
                tempGuardCopy->ownershipTransferred = true;
            }
            if (onDoneCopy) {
                onDoneCopy(
                    false,
                    savedToDownloads
                        ? "حُفظ ملف التحديث وفُتح؛ اسحب SwiftShot إلى مجلد التطبيقات لإتمام التحديث."
                        : "فُتح ملف التحديث؛ اسحب SwiftShot إلى مجلد التطبيقات لإتمام التحديث.");
            }
            return;
        }
        if (onDoneCopy) {
            onDoneCopy(
                false,
                savedToDownloads
                    ? "حُفظ ملف التحديث في التنزيلات لكن تعذّر فتحه تلقائيًا."
                    : "تعذّر فتح ملف التحديث.");
        }
    });
}

} // namespace

UpdateServiceMac::UpdateServiceMac() {
    SemVer parsed{};
    if (SemVer::TryParse(SWIFTSHOT_VERSION_STR, parsed)) {
        _currentVersion = parsed;
    }
}

std::string UpdateServiceMac::CurrentVersionLabelUtf8() const {
    return _currentVersion.ToTagString();
}

void UpdateServiceMac::CheckForUpdateAsync(
    std::function<void(UpdateCheckResultMac)> completion) const {
    if (!completion) {
        return;
    }

    const SemVer currentVersion = _currentVersion;
    auto dispatchResult = [completion = std::move(completion)](UpdateCheckResultMac result) {
        UpdateCheckResultMac copy = std::move(result);
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(copy);
        });
    };

    const bool started = StartDataRequest(
        update_detail::kLatestReleaseApiUrl,
        currentVersion,
        "application/vnd.github+json",
        update_detail::kMaxManifestBytes,
        [currentVersion, dispatchResult](update_detail::SessionOutcome outcome) {
            if (!outcome.ok) {
                dispatchResult(UpdateCheckResultMac{
                    UpdateCheckStatusMac::Error,
                    std::nullopt,
                    !outcome.errorMessageUtf8.empty()
                        ? std::move(outcome.errorMessageUtf8)
                        : std::string("تعذّر الاتصال بخادم التحديثات."),
                });
                return;
            }

            UpdateReleaseInfo info;
            if (!GitHubReleaseParser::TryParseLatestRelease(outcome.body, info)) {
                dispatchResult(UpdateCheckResultMac{
                    UpdateCheckStatusMac::Error,
                    std::nullopt,
                    "استجابة التحديث غير صالحة.",
                });
                return;
            }

            if (GitHubReleaseParser::IsUpdateAvailable(currentVersion, info.version)) {
                dispatchResult(UpdateCheckResultMac{
                    UpdateCheckStatusMac::UpdateAvailable,
                    std::move(info),
                    {},
                });
                return;
            }

            dispatchResult(UpdateCheckResultMac{
                UpdateCheckStatusMac::UpToDate,
                std::move(info),
                {},
            });
        });

    if (!started) {
        dispatchResult(UpdateCheckResultMac{
            UpdateCheckStatusMac::Error,
            std::nullopt,
            "تعذّر تهيئة طلب التحقق من التحديثات.",
        });
    }
}

void UpdateServiceMac::DownloadVerifyAndInstallAsync(
    const UpdateReleaseInfo& release,
    std::function<void(int)> onProgress,
    std::function<void(bool willRelaunch, std::string messageUtf8)> onDone) const {
    const ReleaseAssetInfo* dmgAsset = update_detail::FindAsset(release, DmgAssetName);
    const ReleaseAssetInfo* sumsAsset = update_detail::FindAsset(release, ChecksumsAssetName);
    if (dmgAsset == nullptr || sumsAsset == nullptr) {
        update_detail::ReportDoneOnMain(
            onDone, false, "ملفات التحديث أو ملف التحقق غير متوفرة لهذا الإصدار.");
        return;
    }

    if (!GitHubReleaseParser::IsAllowedGitHubHost(dmgAsset->downloadUrl)
        || !GitHubReleaseParser::IsAllowedGitHubHost(sumsAsset->downloadUrl)) {
        update_detail::ReportDoneOnMain(onDone, false, "رابط التحديث غير موثوق.");
        return;
    }

    if (dmgAsset->sizeBytes > update_detail::kMaxDmgBytes
        || sumsAsset->sizeBytes > update_detail::kMaxChecksumsBytes) {
        update_detail::ReportDoneOnMain(
            onDone, false, "حجم ملف التحديث يتجاوز الحد المسموح.");
        return;
    }

    auto tempGuard = std::make_shared<update_detail::TempDirGuard>();
    if (!update_detail::CreatePrivateTempDir(tempGuard->path)) {
        update_detail::ReportDoneOnMain(onDone, false, "تعذّر إنشاء مجلد التحديث المؤقت.");
        return;
    }

    const SemVer currentVersion = _currentVersion;
    const std::string sumsUrl = sumsAsset->downloadUrl;
    const std::string dmgUrl = dmgAsset->downloadUrl;
    const std::filesystem::path dmgPath = tempGuard->path / DmgAssetName;

    // Step A: Download SHA256SUMS.txt (fail closed if missing, invalid, or oversized).
    const bool sumsStarted = StartDataRequest(
        sumsUrl,
        currentVersion,
        "application/octet-stream",
        update_detail::kMaxChecksumsBytes,
        [tempGuard, dmgUrl, dmgPath, currentVersion, onProgress, onDone](
            update_detail::SessionOutcome sumsOutcome) {
            if (!sumsOutcome.ok) {
                update_detail::ReportDoneOnMain(
                    onDone,
                    false,
                    !sumsOutcome.errorMessageUtf8.empty()
                        ? std::move(sumsOutcome.errorMessageUtf8)
                        : std::string("تعذّر تنزيل ملف بصمات التحقق."));
                return;
            }

            std::string expectedHex;
            if (!GitHubReleaseParser::TryFindExpectedSha256(
                    sumsOutcome.body, UpdateServiceMac::DmgAssetName, expectedHex)) {
                update_detail::ReportDoneOnMain(
                    onDone, false, "تعذّر إيجاد بصمة التحقق (SHA-256) لهذا الإصدار.");
                return;
            }

            // Step B: Download SwiftShot-macOS-arm64.dmg into private mkdtemp directory.
            const bool dmgStarted = StartDownloadRequest(
                dmgUrl,
                currentVersion,
                update_detail::kMaxDmgBytes,
                dmgPath,
                onProgress,
                [tempGuard, dmgPath, expectedHex, onProgress, onDone](
                    update_detail::SessionOutcome dmgOutcome) {
                    if (!dmgOutcome.ok) {
                        update_detail::ReportDoneOnMain(
                            onDone,
                            false,
                            !dmgOutcome.errorMessageUtf8.empty()
                                ? std::move(dmgOutcome.errorMessageUtf8)
                                : std::string("تعذّر تنزيل ملف التحديث."));
                        return;
                    }

                    // Step C: Verify SHA-256 and swap/fallback off the delegate queue.
                    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                        VerifyAndInstallOnBackground(
                            tempGuard, dmgPath, expectedHex, onProgress, onDone);
                    });
                });

            if (!dmgStarted) {
                update_detail::ReportDoneOnMain(
                    onDone, false, "تعذّر بدء تنزيل ملف التحديث.");
            }
        });

    if (!sumsStarted) {
        update_detail::ReportDoneOnMain(onDone, false, "تعذّر بدء تنزيل ملف بصمات التحقق.");
    }
}

bool UpdateServiceMac::VerifyFileSha256(
    const std::filesystem::path& filePath,
    const std::string& expectedShaHexLower) {
    if (filePath.empty() || expectedShaHexLower.size() != 64) {
        return false;
    }
    for (char c : expectedShaHexLower) {
        if (!update_detail::IsLowerHexChar(c)) {
            return false;
        }
    }

    const int fd = ::open(filePath.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return false;
    }

    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        ::close(fd);
        return false;
    }

    CC_SHA256_CTX ctx{};
    if (CC_SHA256_Init(&ctx) != 1) {
        ::close(fd);
        return false;
    }

    std::array<unsigned char, update_detail::kIoChunkBytes> buf{};
    uint64_t totalRead = 0;
    bool readOk = true;
    for (;;) {
        const ssize_t got = ::read(fd, buf.data(), buf.size());
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            readOk = false;
            break;
        }
        if (got == 0) {
            break;
        }
        totalRead += static_cast<uint64_t>(got);
        if (CC_SHA256_Update(&ctx, buf.data(), static_cast<CC_LONG>(got)) != 1) {
            readOk = false;
            break;
        }
    }
    ::close(fd);

    if (!readOk || totalRead == 0) {
        return false;
    }

    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> digest{};
    if (CC_SHA256_Final(digest.data(), &ctx) != 1) {
        return false;
    }

    constexpr char kHexDigits[] = "0123456789abcdef";
    std::array<char, 64> actualHex{};
    for (size_t i = 0; i < digest.size(); ++i) {
        actualHex[i * 2] = kHexDigits[(digest[i] >> 4) & 0x0Fu];
        actualHex[i * 2 + 1] = kHexDigits[digest[i] & 0x0Fu];
    }

    volatile unsigned char diff = 0;
    for (size_t i = 0; i < actualHex.size(); ++i) {
        diff = static_cast<unsigned char>(
            diff | static_cast<unsigned char>(actualHex[i] ^ expectedShaHexLower[i]));
    }
    return diff == 0;
}

} // namespace swiftshot
