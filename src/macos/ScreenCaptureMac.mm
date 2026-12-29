#include "macos/ScreenCaptureMac.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <dispatch/dispatch.h>

namespace swiftshot {

namespace {

constexpr long kMaxCaptureDimension = 16384L;

struct ScreenSnapshot {
    CGRect appKitFrame = CGRectZero;
    double backingScale = 1.0;
};

struct CaptureCompletionState {
    std::function<void(std::vector<CapturedDisplayMac>, bool)> completion;
};

struct DisplayBatchState {
    std::mutex mutex;
    std::vector<CapturedDisplayMac> slots;
    std::vector<bool> succeeded;
    bool anyPermissionError = false;
    std::shared_ptr<CaptureCompletionState> completionState;
};

void DispatchCompletionOnMain(
    std::shared_ptr<CaptureCompletionState> completionState,
    std::vector<CapturedDisplayMac> displays,
    bool permissionDenied) {
    if (!completionState || !completionState->completion) {
        return;
    }
    auto sharedResults = std::make_shared<std::vector<CapturedDisplayMac>>(std::move(displays));
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            if (completionState->completion) {
                completionState->completion(std::move(*sharedResults), permissionDenied);
            }
        }
    });
}

PixelBuffer CGImageToTopDownBGRA32(CGImageRef image) {
    if (image == nullptr) {
        return {};
    }

    const size_t rawW = CGImageGetWidth(image);
    const size_t rawH = CGImageGetHeight(image);
    if (rawW == 0u || rawH == 0u ||
        rawW > static_cast<size_t>(kMaxCaptureDimension) ||
        rawH > static_cast<size_t>(kMaxCaptureDimension)) {
        return {};
    }

    PixelBuffer buffer = PixelBuffer::Create(static_cast<int>(rawW), static_cast<int>(rawH));
    if (buffer.empty()) {
        return {};
    }

    CGColorSpaceRef colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (colorSpace == nullptr) {
        colorSpace = CGColorSpaceCreateDeviceRGB();
    }
    if (colorSpace == nullptr) {
        return {};
    }

    const CGBitmapInfo bitmapInfo =
        static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) |
        static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst);

    CGContextRef ctx = CGBitmapContextCreate(
        buffer.pixels.data(),
        rawW,
        rawH,
        8u,
        static_cast<size_t>(buffer.stride),
        colorSpace,
        bitmapInfo);
    CGColorSpaceRelease(colorSpace);

    if (ctx == nullptr) {
        return {};
    }

    // Quartz bitmap memory row 0 is the top edge while drawing coordinates start at bottom-left,
    // so drawing unflipped directly into the buffer produces top-down BGRA32 matching PixelBuffer.
    const CGRect drawRect = CGRectMake(
        0.0,
        0.0,
        static_cast<CGFloat>(rawW),
        static_cast<CGFloat>(rawH));
    CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 1.0);
    CGContextFillRect(ctx, drawRect);
    CGContextSetBlendMode(ctx, kCGBlendModeNormal);
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, drawRect, image);
    CGContextFlush(ctx);
    CGContextRelease(ctx);

    return buffer;
}

void StartCaptureOnMain(std::shared_ptr<CaptureCompletionState> completionState) {
    @autoreleasepool {
        if (!CGPreflightScreenCaptureAccess()) {
            (void)CGRequestScreenCaptureAccess();
            DispatchCompletionOnMain(std::move(completionState), {}, true);
            return;
        }

        // Snapshot NSScreen geometry and backing scale factors on the main thread
        // before entering ScreenCaptureKit's asynchronous callbacks.
        auto screenMap = std::make_shared<std::unordered_map<uint32_t, ScreenSnapshot>>();
        NSArray<NSScreen*>* screens = [NSScreen screens];
        for (NSScreen* screen in screens) {
            NSNumber* screenNum = screen.deviceDescription[@"NSScreenNumber"];
            if (![screenNum isKindOfClass:[NSNumber class]]) {
                continue;
            }
            const uint32_t displayId = [screenNum unsignedIntValue];
            ScreenSnapshot snap{};
            snap.appKitFrame = screen.frame;
            const double scale = static_cast<double>(screen.backingScaleFactor);
            snap.backingScale = (scale >= 1.0) ? scale : 1.0;
            (*screenMap)[displayId] = snap;
        }

        const CGRect mainBounds = CGDisplayBounds(CGMainDisplayID());
        const double primaryHeight = static_cast<double>(mainBounds.size.height);

        [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                  onScreenWindowsOnly:YES
                                                    completionHandler:^(SCShareableContent* content, NSError* error) {
            @autoreleasepool {
                if (error != nil || content == nil || content.displays.count == 0u) {
                    DispatchCompletionOnMain(completionState, {}, true);
                    return;
                }

                const pid_t selfPid = ::getpid();
                NSMutableArray<SCRunningApplication*>* excludedApps = [NSMutableArray array];
                for (SCRunningApplication* app in content.applications) {
                    if (app.processID == selfPid) {
                        [excludedApps addObject:app];
                    }
                }

                NSArray<SCDisplay*>* displays = content.displays;
                const size_t displayCount = static_cast<size_t>(displays.count);

                auto batch = std::make_shared<DisplayBatchState>();
                batch->slots.resize(displayCount);
                batch->succeeded.assign(displayCount, false);
                batch->completionState = completionState;

                dispatch_group_t group = dispatch_group_create();

                for (size_t i = 0u; i < displayCount; ++i) {
                    SCDisplay* display = displays[static_cast<NSUInteger>(i)];
                    const uint32_t displayId = static_cast<uint32_t>(display.displayID);

                    const CGRect cgFrame = CGRectIsEmpty(display.frame)
                        ? CGDisplayBounds(display.displayID)
                        : display.frame;

                    double scale = 1.0;
                    CGRect appKitFrame = CGRectMake(
                        cgFrame.origin.x,
                        primaryHeight - (cgFrame.origin.y + cgFrame.size.height),
                        cgFrame.size.width,
                        cgFrame.size.height);

                    const auto it = screenMap->find(displayId);
                    if (it != screenMap->end()) {
                        scale = (it->second.backingScale >= 1.0) ? it->second.backingScale : 1.0;
                        appKitFrame = it->second.appKitFrame;
                    }

                    const IntRect cgBoundsPoints{
                        static_cast<int>(std::lround(static_cast<double>(cgFrame.origin.x))),
                        static_cast<int>(std::lround(static_cast<double>(cgFrame.origin.y))),
                        std::max(1, static_cast<int>(std::lround(static_cast<double>(cgFrame.size.width)))),
                        std::max(1, static_cast<int>(std::lround(static_cast<double>(cgFrame.size.height)))),
                    };

                    const long targetWidth = std::clamp<long>(
                        std::lround(static_cast<double>(cgFrame.size.width) * scale),
                        1L,
                        kMaxCaptureDimension);
                    const long targetHeight = std::clamp<long>(
                        std::lround(static_cast<double>(cgFrame.size.height) * scale),
                        1L,
                        kMaxCaptureDimension);

                    SCContentFilter* filter = [[SCContentFilter alloc]
                        initWithDisplay:display
                  excludingApplications:excludedApps
                       exceptingWindows:@[]];
                    SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
                    if (filter == nil || cfg == nil) {
                        continue;
                    }

                    cfg.width = static_cast<size_t>(targetWidth);
                    cfg.height = static_cast<size_t>(targetHeight);
                    cfg.showsCursor = NO;
                    cfg.capturesAudio = NO;
                    cfg.pixelFormat = kCVPixelFormatType_32BGRA;
                    cfg.scalesToFit = YES;

                    const size_t slotIndex = i;
                    dispatch_group_enter(group);
                    [SCScreenshotManager captureImageWithFilter:filter
                                                  configuration:cfg
                                              completionHandler:^(CGImageRef image, NSError* capErr) {
                        @autoreleasepool {
                            if (capErr != nil || image == nullptr) {
                                const bool isPermError =
                                    (capErr != nil &&
                                     [capErr.domain isEqualToString:SCStreamErrorDomain] &&
                                     capErr.code == SCStreamErrorUserDeclined) ||
                                    !CGPreflightScreenCaptureAccess();
                                if (isPermError) {
                                    std::lock_guard<std::mutex> lock(batch->mutex);
                                    batch->anyPermissionError = true;
                                }
                            } else {
                                PixelBuffer pixels = CGImageToTopDownBGRA32(image);
                                if (!pixels.empty()) {
                                    CapturedDisplayMac captured{};
                                    captured.displayId = displayId;
                                    captured.cgBoundsPoints = cgBoundsPoints;
                                    captured.appKitFrameX = static_cast<double>(appKitFrame.origin.x);
                                    captured.appKitFrameY = static_cast<double>(appKitFrame.origin.y);
                                    captured.appKitFrameW = static_cast<double>(appKitFrame.size.width);
                                    captured.appKitFrameH = static_cast<double>(appKitFrame.size.height);
                                    captured.backingScale = scale;
                                    captured.pixels = std::move(pixels);

                                    std::lock_guard<std::mutex> lock(batch->mutex);
                                    batch->slots[slotIndex] = std::move(captured);
                                    batch->succeeded[slotIndex] = true;
                                }
                            }
                        }
                        dispatch_group_leave(group);
                    }];
                }

                dispatch_group_notify(group, dispatch_get_main_queue(), ^{
                    @autoreleasepool {
                        std::vector<CapturedDisplayMac> results;
                        bool permError = false;
                        {
                            std::lock_guard<std::mutex> lock(batch->mutex);
                            permError = batch->anyPermissionError;
                            results.reserve(batch->slots.size());
                            for (size_t i = 0u; i < batch->slots.size(); ++i) {
                                if (batch->succeeded[i] && !batch->slots[i].pixels.empty()) {
                                    results.push_back(std::move(batch->slots[i]));
                                }
                            }
                        }
                        if (results.empty() && !CGPreflightScreenCaptureAccess()) {
                            permError = true;
                        }
                        if (batch->completionState && batch->completionState->completion) {
                            batch->completionState->completion(std::move(results), permError);
                        }
                    }
                });
            }
        }];
    }
}

} // namespace

bool ScreenCaptureMac::HasPermission() noexcept {
    return CGPreflightScreenCaptureAccess();
}

void ScreenCaptureMac::ShowPermissionRecoveryAlert(bool isPostUpdateLikely) {
    void (^presentAlert)(void) = ^{
        @autoreleasepool {
            static constexpr const char* kTitleUtf8 =
                "صلاحية تسجيل الشاشة مطلوبة";
            static constexpr const char* kFirstTimeBodyUtf8 =
                "افتح «إعدادات النظام ← الخصوصية والأمان ← تسجيل الشاشة» وفعّل SwiftShot، ثم أعد تشغيل التطبيق.\n\n"
                "بعد تحديث نسخة غير موقّعة، إن ظهر SwiftShot مفعّلًا، فاحذفه بالزر "
                "\xE2\x81\xA6(-)\xE2\x81\xA9 وأضف "
                "\xE2\x81\xA6/Applications/SwiftShot.app\xE2\x81\xA9 مجددًا، ثم أعد تشغيل التطبيق.";
            static constexpr const char* kPostUpdateBodyUtf8 =
                "تعذّر التقاط الشاشة. افتح «إعدادات النظام ← الخصوصية والأمان ← تسجيل الشاشة» وفعّل SwiftShot.\n\n"
                "إن ظهر SwiftShot مفعّلًا بعد تحديث نسخة غير موقّعة، فاحذفه بالزر "
                "\xE2\x81\xA6(-)\xE2\x81\xA9 وأضف "
                "\xE2\x81\xA6/Applications/SwiftShot.app\xE2\x81\xA9 مجددًا، ثم أعد تشغيل التطبيق.";
            static constexpr const char* kOpenSettingsTitleUtf8 = "فتح إعدادات النظام";
            static constexpr const char* kCloseTitleUtf8 = "إغلاق";

            NSAlert* alert = [[NSAlert alloc] init];
            alert.alertStyle = NSAlertStyleInformational;
            alert.messageText = [NSString stringWithUTF8String:kTitleUtf8];
            alert.informativeText = [NSString stringWithUTF8String:
                isPostUpdateLikely ? kPostUpdateBodyUtf8 : kFirstTimeBodyUtf8];

            NSAppearance* darkAppearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
            if (darkAppearance != nil) {
                alert.window.appearance = darkAppearance;
            }
            if (alert.window.contentView != nil) {
                alert.window.contentView.userInterfaceLayoutDirection =
                    NSUserInterfaceLayoutDirectionRightToLeft;
            }

            [alert addButtonWithTitle:[NSString stringWithUTF8String:kOpenSettingsTitleUtf8]];
            [alert addButtonWithTitle:[NSString stringWithUTF8String:kCloseTitleUtf8]];

            [NSApp activate];
            const NSModalResponse response = [alert runModal];
            if (response == NSAlertFirstButtonReturn) {
                NSURL* settingsUrl = [NSURL URLWithString:
                    @"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"];
                if (settingsUrl != nil) {
                    [[NSWorkspace sharedWorkspace] openURL:settingsUrl];
                }
            }
        }
    };

    if ([NSThread isMainThread]) {
        presentAlert();
    } else {
        dispatch_async(dispatch_get_main_queue(), presentAlert);
    }
}

void ScreenCaptureMac::CaptureAllDisplaysAsync(
    std::function<void(std::vector<CapturedDisplayMac>, bool permissionDenied)> completion) {
    if (!completion) {
        return;
    }
    auto completionState = std::make_shared<CaptureCompletionState>();
    completionState->completion = std::move(completion);

    if ([NSThread isMainThread]) {
        StartCaptureOnMain(std::move(completionState));
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            StartCaptureOnMain(completionState);
        });
    }
}

} // namespace swiftshot
