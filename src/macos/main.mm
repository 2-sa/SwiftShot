#include "core/Settings.hpp"
#include "macos/AppDelegate.hpp"

#import <AppKit/AppKit.h>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <filesystem>
#include <system_error>

namespace {

enum class LockResult {
    Acquired,
    AlreadyRunning,
    Error,
};

struct SingleInstanceLock {
    int fd = -1;

    ~SingleInstanceLock() {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    SingleInstanceLock() = default;
    SingleInstanceLock(const SingleInstanceLock&) = delete;
    SingleInstanceLock& operator=(const SingleInstanceLock&) = delete;

    LockResult Acquire(const std::filesystem::path& lockPath) {
        const std::filesystem::path parentDir = lockPath.parent_path();
        if (!parentDir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parentDir, ec);
            if (ec) {
                return LockResult::Error;
            }
        }

        const int openedFd = ::open(
            lockPath.c_str(),
            O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW,
            static_cast<mode_t>(0600));
        if (openedFd < 0) {
            return LockResult::Error;
        }

        int flockRc = 0;
        do {
            flockRc = ::flock(openedFd, LOCK_EX | LOCK_NB);
        } while (flockRc != 0 && errno == EINTR);

        if (flockRc != 0) {
            const int savedErr = errno;
            ::close(openedFd);
            if (savedErr == EWOULDBLOCK || savedErr == EAGAIN) {
                return LockResult::AlreadyRunning;
            }
            return LockResult::Error;
        }

        fd = openedFd;
        return LockResult::Acquired;
    }
};

} // namespace

int main(int argc, const char* argv[]) {
    (void)argc;
    (void)argv;

    @autoreleasepool {
        const std::filesystem::path settingsPath = swiftshot::GetDefaultSettingsFilePath();
        const std::filesystem::path lockDir = settingsPath.parent_path();
        const std::filesystem::path lockPath = lockDir.empty()
            ? std::filesystem::path("SwiftShot.lock")
            : (lockDir / "SwiftShot.lock");

        SingleInstanceLock instanceLock;
        const LockResult lockResult = instanceLock.Acquire(lockPath);
        if (lockResult == LockResult::AlreadyRunning) {
            return 0;
        }
        if (lockResult == LockResult::Error) {
            return 1;
        }

        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];

        SwiftShotAppDelegate* delegate = [[SwiftShotAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
        app.delegate = nil;
    }
    return 0;
}
