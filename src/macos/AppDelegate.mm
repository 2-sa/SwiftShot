#include "macos/AppDelegate.hpp"

#include "core/Settings.hpp"
#include "core/UpdateManifest.hpp"
#include "macos/GlobalHotkeyMac.hpp"
#include "macos/LoginItemMac.hpp"
#include "macos/OverlayWindowMac.hpp"
#include "macos/ScreenCaptureMac.hpp"
#include "macos/SettingsWindowMac.hpp"
#include "macos/UpdateServiceMac.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>
#include <dispatch/dispatch.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace swiftshot::app_detail {

NSString* NsStringFromUtf8(std::string_view utf8) {
    if (utf8.empty()) {
        return @"";
    }
    NSString* str = [[NSString alloc] initWithBytes:utf8.data()
                                             length:utf8.size()
                                           encoding:NSUTF8StringEncoding];
    return str != nil ? str : @"";
}

std::string WrapLtrIsolate(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 6u);
    out.append("\xE2\x81\xA6"); // U+2066 LEFT-TO-RIGHT ISOLATE
    out.append(text.data(), text.size());
    out.append("\xE2\x81\xA9"); // U+2069 POP DIRECTIONAL ISOLATE
    return out;
}

bool IsDmgFallbackOpenedMessage(std::string_view messageUtf8) noexcept {
    // Distinguishes successful DMG fallback ("حُفظ ملف التحديث وفُتح..." or
    // "فُتح ملف التحديث...") from real errors ("تعذّر فتح ملف التحديث.") or
    // save-without-open outcomes.
    constexpr std::string_view kSavedAndOpenedMarker = "حُفظ ملف التحديث وفُتح";
    constexpr std::string_view kOpenedOnlyMarker = "فُتح ملف التحديث";
    return messageUtf8.find(kSavedAndOpenedMarker) != std::string_view::npos ||
           messageUtf8.find(kOpenedOnlyMarker) != std::string_view::npos;
}

NSModalResponse PresentDarkAlert(
    std::string_view titleUtf8,
    std::string_view messageUtf8,
    std::string_view primaryButtonUtf8,
    std::string_view secondaryButtonUtf8 = {}) {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleInformational;
    alert.messageText = NsStringFromUtf8(titleUtf8);
    alert.informativeText = NsStringFromUtf8(messageUtf8);

    NSAppearance* darkAppearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    if (darkAppearance != nil) {
        alert.window.appearance = darkAppearance;
    }
    if (alert.window.contentView != nil) {
        alert.window.contentView.userInterfaceLayoutDirection =
            NSUserInterfaceLayoutDirectionRightToLeft;
    }

    [alert addButtonWithTitle:NsStringFromUtf8(primaryButtonUtf8)];
    if (!secondaryButtonUtf8.empty()) {
        [alert addButtonWithTitle:NsStringFromUtf8(secondaryButtonUtf8)];
    }

    [NSApp activate];
    return [alert runModal];
}

NSImage* LoadStatusBarIcon() {
    NSURL* iconUrl = [[NSBundle mainBundle] URLForResource:@"SwiftShot" withExtension:@"png"];
    if (iconUrl != nil) {
        NSImage* loaded = [[NSImage alloc] initWithContentsOfURL:iconUrl];
        if (loaded != nil) {
            [loaded setSize:NSMakeSize(18.0, 18.0)];
            [loaded setTemplate:NO];
            return loaded;
        }
    }

    NSImage* fallback = [NSImage imageWithSystemSymbolName:@"camera.viewfinder"
                                accessibilityDescription:@"SwiftShot"];
    if (fallback != nil) {
        [fallback setSize:NSMakeSize(18.0, 18.0)];
        [fallback setTemplate:YES];
    }
    return fallback;
}

} // namespace swiftshot::app_detail

@implementation SwiftShotAppDelegate {
    std::unique_ptr<swiftshot::SettingsStore> _settingsStore;
    swiftshot::AppSettings _settings;
    swiftshot::GlobalHotkeyMac _hotkey;
    swiftshot::UpdateServiceMac _updater;

    std::unique_ptr<swiftshot::OverlaySessionMac> _overlay;
    std::unique_ptr<swiftshot::SettingsWindowMac> _settingsWin;
    std::optional<swiftshot::UpdateReleaseInfo> _availableUpdate;

    NSStatusItem* _statusItem;
    NSMenu* _statusMenu;
    NSMenuItem* _updateMenuItem;

    uint64_t _overlayGeneration;
    uint64_t _settingsGeneration;

    bool _terminating;
    bool _captureInFlight;
    bool _hasCapturedSuccessfully;
    bool _hotkeyListening;
    bool _updateCheckInFlight;
    bool _updateInstallBusy;
}

- (BOOL)hasBundleIdentifier {
    NSString* bundleId = [[NSBundle mainBundle] bundleIdentifier];
    return bundleId != nil && bundleId.length > 0u;
}

- (void)setupStatusBar {
    _statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    if (_statusItem == nil) {
        return;
    }

    NSStatusBarButton* button = _statusItem.button;
    if (button != nil) {
        NSImage* icon = swiftshot::app_detail::LoadStatusBarIcon();
        if (icon != nil) {
            button.image = icon;
            button.imagePosition = NSImageOnly;
            button.imageScaling = NSImageScaleProportionallyDown;
        } else {
            button.title = @"SwiftShot";
        }
    }

    _statusMenu = [[NSMenu alloc] initWithTitle:@"SwiftShot"];
    _statusMenu.autoenablesItems = NO;
    _statusMenu.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;
    NSAppearance* darkAppearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    if (darkAppearance != nil) {
        _statusMenu.appearance = darkAppearance;
    }

    auto makeItem = [self](NSString* title, SEL action) -> NSMenuItem* {
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                      action:action
                                               keyEquivalent:@""];
        item.target = self;
        return item;
    };

    [_statusMenu addItem:makeItem(@"التقاط", @selector(onCaptureMenuItemClicked:))];
    [_statusMenu addItem:makeItem(@"التقاط كامل الشاشة", @selector(onCaptureFullScreenMenuItemClicked:))];
    [_statusMenu addItem:[NSMenuItem separatorItem]];
    [_statusMenu addItem:makeItem(@"الإعدادات", @selector(onSettingsMenuItemClicked:))];

    _updateMenuItem = makeItem(@"التحقق من التحديثات", @selector(onUpdateMenuItemClicked:));
    [_statusMenu addItem:_updateMenuItem];

    [_statusMenu addItem:[NSMenuItem separatorItem]];
    [_statusMenu addItem:makeItem(@"خروج", @selector(onQuitMenuItemClicked:))];

    _statusItem.menu = _statusMenu;
    [self updateStatusTooltip];
    [self updateMenuItems];
}

- (void)updateStatusTooltip {
    if (_statusItem == nil || _statusItem.button == nil) {
        return;
    }
    const std::string hotkeyLabel = swiftshot::GlobalHotkeyMac::FormatHotkeyUtf8(
        _settings.hotkeyModifiers, _settings.hotkeyVirtualKey);
    const std::string tooltipUtf8 = "SwiftShot — اضغط " + hotkeyLabel + " للالتقاط";
    _statusItem.button.toolTip = swiftshot::app_detail::NsStringFromUtf8(tooltipUtf8);
}

- (void)updateMenuItems {
    if (_updateMenuItem == nil) {
        return;
    }
    if (_updateInstallBusy) {
        _updateMenuItem.title = @"جارٍ التحديث...";
        _updateMenuItem.enabled = NO;
    } else if (_updateCheckInFlight) {
        _updateMenuItem.title = @"جارٍ التحقق...";
        _updateMenuItem.enabled = NO;
    } else if (_availableUpdate.has_value()) {
        const std::string titleUtf8 =
            "تحديث متاح (" + swiftshot::app_detail::WrapLtrIsolate(_availableUpdate->tagName) + ")";
        _updateMenuItem.title = swiftshot::app_detail::NsStringFromUtf8(titleUtf8);
        _updateMenuItem.enabled = YES;
    } else {
        _updateMenuItem.title = @"التحقق من التحديثات";
        _updateMenuItem.enabled = YES;
    }
}

- (BOOL)registerGlobalHotkey {
    __weak SwiftShotAppDelegate* weakSelf = self;
    return _hotkey.Register(
               _settings.hotkeyModifiers,
               _settings.hotkeyVirtualKey,
               [weakSelf]() {
                   __strong SwiftShotAppDelegate* strongSelf = weakSelf;
                   if (strongSelf != nil) {
                       [strongSelf scheduleCaptureFullScreen:NO fromMenu:NO];
                   }
               })
        ? YES
        : NO;
}

- (void)showHotkeyConflictAlertDeferred {
    __weak SwiftShotAppDelegate* weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong SwiftShotAppDelegate* strongSelf = weakSelf;
        if (strongSelf == nil || strongSelf->_terminating) {
            return;
        }
        (void)swiftshot::app_detail::PresentDarkAlert(
            "تعذّر تسجيل الاختصار",
            "قد يستخدمه تطبيق آخر؛ غيّره من الإعدادات.",
            "حسنًا");
    });
}

- (void)enqueueNotificationWithTitle:(NSString*)title
                                body:(NSString*)body
                            isUpdate:(BOOL)isUpdate {
    if (_terminating || !_settings.showNotifications || ![self hasBundleIdentifier]) {
        return;
    }

    UNMutableNotificationContent* content = [[UNMutableNotificationContent alloc] init];
    content.title = title != nil ? title : @"SwiftShot";
    content.body = body != nil ? body : @"";
    content.sound = [UNNotificationSound defaultSound];
    if (isUpdate) {
        content.userInfo = @{@"swiftshotAction": @"update"};
    }

    NSString* identifier = [[NSUUID UUID] UUIDString];
    UNNotificationRequest* request = [UNNotificationRequest requestWithIdentifier:identifier
                                                                          content:content
                                                                          trigger:nil];
    UNUserNotificationCenter* center = [UNUserNotificationCenter currentNotificationCenter];
    [center addNotificationRequest:request withCompletionHandler:nil];
}

- (void)showNotificationWithTitle:(NSString*)title
                             body:(NSString*)body
                         isUpdate:(BOOL)isUpdate {
    if (_terminating || !_settings.showNotifications || ![self hasBundleIdentifier]) {
        return;
    }

    UNUserNotificationCenter* center = [UNUserNotificationCenter currentNotificationCenter];
    center.delegate = self;

    NSString* titleCopy = [title copy];
    NSString* bodyCopy = [body copy];
    __weak SwiftShotAppDelegate* weakSelf = self;

    [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* notifSettings) {
        const UNAuthorizationStatus status = notifSettings.authorizationStatus;
        if (status == UNAuthorizationStatusAuthorized ||
            status == UNAuthorizationStatusProvisional) {
            dispatch_async(dispatch_get_main_queue(), ^{
                __strong SwiftShotAppDelegate* strongSelf = weakSelf;
                if (strongSelf != nil) {
                    [strongSelf enqueueNotificationWithTitle:titleCopy
                                                        body:bodyCopy
                                                    isUpdate:isUpdate];
                }
            });
            return;
        }

        if (status == UNAuthorizationStatusNotDetermined) {
            [center requestAuthorizationWithOptions:(UNAuthorizationOptionAlert |
                                                     UNAuthorizationOptionSound)
                                  completionHandler:^(BOOL granted, NSError* error) {
                if (!granted || error != nil) {
                    return;
                }
                dispatch_async(dispatch_get_main_queue(), ^{
                    __strong SwiftShotAppDelegate* strongSelf = weakSelf;
                    if (strongSelf != nil) {
                        [strongSelf enqueueNotificationWithTitle:titleCopy
                                                            body:bodyCopy
                                                        isUpdate:isUpdate];
                    }
                });
            }];
        }
    }];
}

- (void)scheduleCaptureFullScreen:(BOOL)fullScreen fromMenu:(BOOL)fromMenu {
    if (_terminating || _captureInFlight || (_overlay && _overlay->IsOpen())) {
        return;
    }

    __weak SwiftShotAppDelegate* weakSelf = self;
    if (fromMenu) {
        // Let AppKit dismiss the NSMenu and its shadow before ScreenCaptureKit captures.
        const dispatch_time_t delay =
            dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(90ULL * NSEC_PER_MSEC));
        dispatch_after(delay, dispatch_get_main_queue(), ^{
            __strong SwiftShotAppDelegate* strongSelf = weakSelf;
            if (strongSelf != nil) {
                [strongSelf beginCaptureFullScreen:fullScreen];
            }
        });
        return;
    }

    if ([NSThread isMainThread]) {
        [self beginCaptureFullScreen:fullScreen];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong SwiftShotAppDelegate* strongSelf = weakSelf;
            if (strongSelf != nil) {
                [strongSelf beginCaptureFullScreen:fullScreen];
            }
        });
    }
}

- (void)beginCaptureFullScreen:(BOOL)fullScreen {
    if (_terminating || _captureInFlight || (_overlay && _overlay->IsOpen())) {
        return;
    }

    _captureInFlight = true;
    const bool hadPermissionBefore = swiftshot::ScreenCaptureMac::HasPermission();
    __weak SwiftShotAppDelegate* weakSelf = self;

    swiftshot::ScreenCaptureMac::CaptureAllDisplaysAsync(
        [weakSelf, fullScreen, hadPermissionBefore](
            std::vector<swiftshot::CapturedDisplayMac> displays,
            bool permissionDenied) {
            __strong SwiftShotAppDelegate* strongSelf = weakSelf;
            if (strongSelf == nil || strongSelf->_terminating) {
                return;
            }

            if (permissionDenied) {
                const bool postUpdateLikely =
                    hadPermissionBefore || strongSelf->_hasCapturedSuccessfully;
                swiftshot::ScreenCaptureMac::ShowPermissionRecoveryAlert(postUpdateLikely);
                strongSelf->_captureInFlight = false;
                return;
            }

            if (displays.empty()) {
                strongSelf->_captureInFlight = false;
                [strongSelf showNotificationWithTitle:@"SwiftShot"
                                                 body:@"تعذّر التقاط الشاشة."
                                             isUpdate:NO];
                return;
            }

            strongSelf->_hasCapturedSuccessfully = true;
            strongSelf->_captureInFlight = false;

            const uint64_t overlayGen = ++strongSelf->_overlayGeneration;
            __weak SwiftShotAppDelegate* cbWeakSelf = strongSelf;

            auto onColorChanged = [cbWeakSelf](const std::string& colorHex) {
                __strong SwiftShotAppDelegate* s = cbWeakSelf;
                if (s == nil || s->_terminating || colorHex.empty() ||
                    s->_settings.defaultColorHex == colorHex) {
                    return;
                }
                s->_settings.defaultColorHex = colorHex;
                if (s->_settingsStore) {
                    s->_settingsStore->Save(s->_settings);
                }
            };

            auto onNotify = [cbWeakSelf](const std::string& titleUtf8, const std::string& bodyUtf8) {
                __strong SwiftShotAppDelegate* s = cbWeakSelf;
                if (s == nil || s->_terminating) {
                    return;
                }
                [s showNotificationWithTitle:swiftshot::app_detail::NsStringFromUtf8(titleUtf8)
                                        body:swiftshot::app_detail::NsStringFromUtf8(bodyUtf8)
                                    isUpdate:NO];
            };

            auto onClosed = [cbWeakSelf, overlayGen]() {
                __weak SwiftShotAppDelegate* blockWeakSelf = cbWeakSelf;
                dispatch_async(dispatch_get_main_queue(), ^{
                    __strong SwiftShotAppDelegate* s = blockWeakSelf;
                    if (s != nil && s->_overlayGeneration == overlayGen) {
                        s->_overlay.reset();
                    }
                });
            };

            strongSelf->_overlay = std::make_unique<swiftshot::OverlaySessionMac>(
                std::move(displays),
                strongSelf->_settings,
                fullScreen ? true : false,
                std::move(onColorChanged),
                std::move(onNotify),
                std::move(onClosed));

            if (!strongSelf->_overlay->Show()) {
                strongSelf->_overlay.reset();
            }
        });
}

- (void)openSettings {
    if (_terminating) {
        return;
    }
    if (_settingsWin && _settingsWin->IsOpen()) {
        _settingsWin->FocusIfOpen();
        return;
    }

    const uint64_t settingsGen = ++_settingsGeneration;
    __weak SwiftShotAppDelegate* weakSelf = self;

    auto onCheckUpdate =
        [weakSelf](std::function<void(swiftshot::UpdateCheckResultMac)> completion) {
            __strong SwiftShotAppDelegate* s = weakSelf;
            if (s == nil || s->_terminating) {
                return;
            }
            if (s->_updateInstallBusy) {
                if (completion) {
                    completion(swiftshot::UpdateCheckResultMac{
                        swiftshot::UpdateCheckStatusMac::Error,
                        std::nullopt,
                        "عملية تحديث أخرى قيد التنفيذ.",
                    });
                }
                return;
            }
            if (s->_updateCheckInFlight) {
                if (completion) {
                    completion(swiftshot::UpdateCheckResultMac{
                        swiftshot::UpdateCheckStatusMac::Error,
                        std::nullopt,
                        "عملية التحقق من التحديثات قيد التنفيذ.",
                    });
                }
                return;
            }
            s->_updateCheckInFlight = true;
            [s updateMenuItems];
            __weak SwiftShotAppDelegate* innerWeak = s;
            s->_updater.CheckForUpdateAsync(
                [innerWeak, completion = std::move(completion)](
                    swiftshot::UpdateCheckResultMac result) mutable {
                    __strong SwiftShotAppDelegate* innerSelf = innerWeak;
                    if (innerSelf != nil) {
                        innerSelf->_updateCheckInFlight = false;
                        if (!innerSelf->_terminating) {
                            if (result.status == swiftshot::UpdateCheckStatusMac::UpdateAvailable &&
                                result.release.has_value()) {
                                innerSelf->_availableUpdate = *result.release;
                            } else if (result.status == swiftshot::UpdateCheckStatusMac::UpToDate) {
                                innerSelf->_availableUpdate.reset();
                            }
                            [innerSelf updateMenuItems];
                        }
                    }
                    if (completion) {
                        completion(std::move(result));
                    }
                });
        };

    auto onInstallUpdate = [weakSelf](const swiftshot::UpdateReleaseInfo& release,
                                      std::function<void(int)> onProgress,
                                      std::function<void(bool, std::string)> onDone) {
        __strong SwiftShotAppDelegate* s = weakSelf;
        if (s == nil || s->_terminating) {
            if (onDone) {
                onDone(false, "أُغلق التطبيق.");
            }
            return;
        }
        [s confirmAndInstallUpdate:release
                      fromSettings:YES
                        onProgress:std::move(onProgress)
                            onDone:std::move(onDone)];
    };

    auto onHotkeyListening = [weakSelf](bool listening) {
        __strong SwiftShotAppDelegate* s = weakSelf;
        if (s == nil || s->_terminating) {
            return;
        }
        s->_hotkeyListening = listening;
        if (listening) {
            s->_hotkey.Unregister();
        } else {
            (void)[s registerGlobalHotkey];
        }
    };

    auto onSaved = [weakSelf](const swiftshot::AppSettings& updated) {
        __strong SwiftShotAppDelegate* s = weakSelf;
        if (s == nil || s->_terminating) {
            return;
        }
        swiftshot::AppSettings merged = updated;
        merged.defaultColorHex = s->_settings.defaultColorHex;
        s->_settings = merged;
        if (s->_settingsStore) {
            s->_settingsStore->Save(s->_settings);
        }
        swiftshot::LoginItemMac::SetEnabled(s->_settings.startWithWindows);
        [s updateStatusTooltip];
        if (![s registerGlobalHotkey]) {
            [s showHotkeyConflictAlertDeferred];
        }
    };

    auto onClosed = [weakSelf, settingsGen]() {
        __weak SwiftShotAppDelegate* blockWeakSelf = weakSelf;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong SwiftShotAppDelegate* s = blockWeakSelf;
            if (s == nil || s->_settingsGeneration != settingsGen) {
                return;
            }
            s->_settingsWin.reset();
            if (s->_hotkeyListening && !s->_terminating) {
                s->_hotkeyListening = false;
                (void)[s registerGlobalHotkey];
            }
        });
    };

    _settingsWin = std::make_unique<swiftshot::SettingsWindowMac>(
        _settings,
        _updater.CurrentVersionLabelUtf8(),
        _availableUpdate,
        std::move(onCheckUpdate),
        std::move(onInstallUpdate),
        std::move(onHotkeyListening),
        std::move(onSaved),
        std::move(onClosed));
    _settingsWin->Show();
}

- (void)confirmAndInstallUpdate:(const swiftshot::UpdateReleaseInfo&)release
                   fromSettings:(BOOL)fromSettings
                     onProgress:(std::function<void(int)>)onProgress
                         onDone:(std::function<void(bool, std::string)>)onDone {
    if (_terminating) {
        if (onDone) {
            onDone(false, "أُغلق التطبيق.");
        }
        return;
    }
    if (_updateInstallBusy) {
        if (onDone) {
            // Non-alarming busy notice when another update (e.g. from Menu Bar) is already running.
            onDone(true, "عملية تحديث أخرى قيد التنفيذ.");
        }
        return;
    }

    _updateInstallBusy = true;
    [self updateMenuItems];

    const swiftshot::UpdateReleaseInfo releaseCopy = release;
    const std::string tagIsolated = swiftshot::app_detail::WrapLtrIsolate(releaseCopy.tagName);
    const std::string promptBody =
        "سيُنزّل التحديث " + tagIsolated + " ويُتحقّق من سلامته قبل التثبيت.\n\n"
        "تنبيه: بعد تحديث نسخة macOS غير موقّعة، قد تحتاج إلى إزالة SwiftShot بالزر "
        "\xE2\x81\xA6(-)\xE2\x81\xA9 ثم إضافته مجددًا في "
        "«إعدادات النظام ← الخصوصية والأمان ← تسجيل الشاشة».";

    const NSModalResponse response = swiftshot::app_detail::PresentDarkAlert(
        "تأكيد تثبيت التحديث",
        promptBody,
        "تثبيت التحديث",
        "إلغاء");

    if (response != NSAlertFirstButtonReturn || _terminating) {
        _updateInstallBusy = false;
        [self updateMenuItems];
        if (onDone) {
            // Restore clean available-update status in Settings instead of showing an error or
            // claiming a relaunch is underway.
            onDone(true, "تحديث متاح: " + tagIsolated);
        }
        return;
    }

    __weak SwiftShotAppDelegate* weakSelf = self;
    auto wrappedOnDone = [weakSelf, fromSettings, onDone = std::move(onDone)](
                             bool willRelaunch, std::string messageUtf8) mutable {
        const bool dmgOpened =
            !willRelaunch && swiftshot::app_detail::IsDmgFallbackOpenedMessage(messageUtf8);
        const bool uiSuccess = willRelaunch || dmgOpened;

        __strong SwiftShotAppDelegate* s = weakSelf;
        if (s != nil && !willRelaunch) {
            s->_updateInstallBusy = false;
            [s updateMenuItems];
        }

        if (onDone) {
            onDone(uiSuccess, messageUtf8);
        }

        if (s == nil || s->_terminating) {
            return;
        }

        if (willRelaunch) {
            const dispatch_time_t delay =
                dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(0.2 * NSEC_PER_SEC));
            dispatch_after(delay, dispatch_get_main_queue(), ^{
                __strong SwiftShotAppDelegate* delayedSelf = weakSelf;
                if (delayedSelf == nil || delayedSelf->_terminating) {
                    return;
                }
                [NSApp terminate:nil];
            });
            return;
        }

        if (!fromSettings) {
            const std::string fallbackMsg = !messageUtf8.empty()
                ? messageUtf8
                : std::string("تعذّر تثبيت التحديث.");
            const std::string alertTitle = dmgOpened
                ? ((messageUtf8.find("حُفظ ملف التحديث وفُتح") != std::string::npos)
                       ? "حُفظ ملف التحديث"
                       : "فُتح ملف التحديث")
                : "تعذّر تثبيت التحديث";
            (void)swiftshot::app_detail::PresentDarkAlert(
                alertTitle,
                fallbackMsg,
                "حسنًا");
        }
    };

    _updater.DownloadVerifyAndInstallAsync(
        releaseCopy,
        std::move(onProgress),
        std::move(wrappedOnDone));
}

- (void)runStartupUpdateCheck {
    if (_terminating || !_settings.autoUpdateOnStartup || _updateCheckInFlight || _updateInstallBusy) {
        return;
    }

    _updateCheckInFlight = true;
    [self updateMenuItems];

    __weak SwiftShotAppDelegate* weakSelf = self;
    _updater.CheckForUpdateAsync([weakSelf](swiftshot::UpdateCheckResultMac result) {
        __strong SwiftShotAppDelegate* s = weakSelf;
        if (s == nil) {
            return;
        }
        s->_updateCheckInFlight = false;
        if (s->_terminating) {
            return;
        }
        if (!s->_settings.autoUpdateOnStartup || s->_updateInstallBusy ||
            result.status != swiftshot::UpdateCheckStatusMac::UpdateAvailable ||
            !result.release.has_value()) {
            [s updateMenuItems];
            return;
        }

        // Notify-only policy: never auto-download or auto-replace the app bundle at startup.
        s->_availableUpdate = *result.release;
        [s updateMenuItems];
        if (s->_settingsWin && s->_settingsWin->IsOpen()) {
            s->_settingsWin->SetAvailableUpdate(s->_availableUpdate);
        }

        if (s->_settings.showNotifications) {
            const std::string bodyUtf8 =
                "الإصدار " + swiftshot::app_detail::WrapLtrIsolate(s->_availableUpdate->tagName) +
                " جاهز للتثبيت من القائمة أو الإعدادات.";
            [s showNotificationWithTitle:@"تحديث جديد متاح لـ SwiftShot"
                                    body:swiftshot::app_detail::NsStringFromUtf8(bodyUtf8)
                                isUpdate:YES];
        }
    });
}

- (void)onCaptureMenuItemClicked:(id)sender {
    (void)sender;
    [self scheduleCaptureFullScreen:NO fromMenu:YES];
}

- (void)onCaptureFullScreenMenuItemClicked:(id)sender {
    (void)sender;
    [self scheduleCaptureFullScreen:YES fromMenu:YES];
}

- (void)onSettingsMenuItemClicked:(id)sender {
    (void)sender;
    [self openSettings];
}

- (void)onUpdateMenuItemClicked:(id)sender {
    (void)sender;
    if (_terminating || _updateInstallBusy || _updateCheckInFlight) {
        return;
    }

    if (_availableUpdate.has_value()) {
        [self confirmAndInstallUpdate:*_availableUpdate
                         fromSettings:NO
                           onProgress:nullptr
                               onDone:nullptr];
        return;
    }

    _updateCheckInFlight = true;
    [self updateMenuItems];

    __weak SwiftShotAppDelegate* weakSelf = self;
    _updater.CheckForUpdateAsync([weakSelf](swiftshot::UpdateCheckResultMac result) {
        __strong SwiftShotAppDelegate* s = weakSelf;
        if (s == nil) {
            return;
        }
        s->_updateCheckInFlight = false;
        if (s->_terminating) {
            return;
        }

        switch (result.status) {
            case swiftshot::UpdateCheckStatusMac::UpdateAvailable:
                if (result.release.has_value()) {
                    s->_availableUpdate = *result.release;
                    [s updateMenuItems];
                    if (s->_settingsWin && s->_settingsWin->IsOpen()) {
                        s->_settingsWin->SetAvailableUpdate(s->_availableUpdate);
                    }
                    [s confirmAndInstallUpdate:*s->_availableUpdate
                                  fromSettings:NO
                                    onProgress:nullptr
                                        onDone:nullptr];
                } else {
                    [s updateMenuItems];
                    (void)swiftshot::app_detail::PresentDarkAlert(
                        "تعذّر التحقق من التحديثات",
                        "تعذّر قراءة بيانات التحديث.",
                        "حسنًا");
                }
                break;

            case swiftshot::UpdateCheckStatusMac::UpToDate: {
                s->_availableUpdate.reset();
                [s updateMenuItems];
                if (s->_settingsWin && s->_settingsWin->IsOpen()) {
                    s->_settingsWin->SetAvailableUpdate(std::nullopt);
                }
                const std::string versionIsolated =
                    swiftshot::app_detail::WrapLtrIsolate(s->_updater.CurrentVersionLabelUtf8());
                const std::string msg = "تستخدم أحدث إصدار (" + versionIsolated + ").";
                (void)swiftshot::app_detail::PresentDarkAlert("SwiftShot محدّث", msg, "حسنًا");
                break;
            }

            case swiftshot::UpdateCheckStatusMac::Error: {
                [s updateMenuItems];
                const std::string msg = !result.errorMessageUtf8.empty()
                    ? result.errorMessageUtf8
                    : std::string("تعذّر التحقق من التحديثات.");
                (void)swiftshot::app_detail::PresentDarkAlert(
                    "تعذّر التحقق من التحديثات",
                    msg,
                    "حسنًا");
                break;
            }
        }
    });
}

- (void)onQuitMenuItemClicked:(id)sender {
    (void)sender;
    _terminating = true;
    _hotkey.Unregister();
    if (_overlay) {
        _overlay->CloseSafely();
        _overlay.reset();
    }
    _settingsWin.reset();
    [NSApp terminate:nil];
}

// MARK: - NSApplicationDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;

    _settingsStore = std::make_unique<swiftshot::SettingsStore>(
        swiftshot::GetDefaultSettingsFilePath());
    _settings = _settingsStore->Load();

    swiftshot::LoginItemMac::SetEnabled(_settings.startWithWindows);

    if ([self hasBundleIdentifier]) {
        [UNUserNotificationCenter currentNotificationCenter].delegate = self;
    }

    [self setupStatusBar];

    if (![self registerGlobalHotkey]) {
        [self showHotkeyConflictAlertDeferred];
    }

    // Notify-only startup update check, strictly gated on autoUpdateOnStartup.
    if (_settings.autoUpdateOnStartup) {
        __weak SwiftShotAppDelegate* weakSelf = self;
        const dispatch_time_t delay =
            dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(3ULL * NSEC_PER_SEC));
        dispatch_after(delay, dispatch_get_main_queue(), ^{
            __strong SwiftShotAppDelegate* strongSelf = weakSelf;
            if (strongSelf == nil || strongSelf->_terminating ||
                !strongSelf->_settings.autoUpdateOnStartup) {
                return;
            }
            [strongSelf runStartupUpdateCheck];
        });
    }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return NO;
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    (void)notification;
    _terminating = true;
    _hotkey.Unregister();

    if (_overlay) {
        _overlay->CloseSafely();
        _overlay.reset();
    }
    _settingsWin.reset();

    if (_statusItem != nil) {
        [[NSStatusBar systemStatusBar] removeStatusItem:_statusItem];
        _statusItem = nil;
    }
    _updateMenuItem = nil;
    _statusMenu = nil;
}

// MARK: - UNUserNotificationCenterDelegate

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
       willPresentNotification:(UNNotification*)notification
         withCompletionHandler:
             (void (^)(UNNotificationPresentationOptions options))completionHandler {
    (void)center;
    (void)notification;
    completionHandler(UNNotificationPresentationOptionBanner |
                      UNNotificationPresentationOptionList |
                      UNNotificationPresentationOptionSound);
}

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
didReceiveNotificationResponse:(UNNotificationResponse*)response
         withCompletionHandler:(void (^)(void))completionHandler {
    (void)center;
    NSDictionary* userInfo = response.notification.request.content.userInfo;
    id action = userInfo[@"swiftshotAction"];
    if ([action isKindOfClass:[NSString class]] && [action isEqualToString:@"update"]) {
        __weak SwiftShotAppDelegate* weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong SwiftShotAppDelegate* strongSelf = weakSelf;
            if (strongSelf != nil && !strongSelf->_terminating) {
                [strongSelf onUpdateMenuItemClicked:nil];
            }
        });
    }
    completionHandler();
}

@end
