#include "macos/SettingsWindowMac.hpp"
#include "macos/GlobalHotkeyMac.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>

typedef NS_ENUM(NSInteger, SwiftShotSettingsButtonStyle) {
    SwiftShotSettingsButtonStylePrimary = 0,
    SwiftShotSettingsButtonStyleSecondary = 1,
    SwiftShotSettingsButtonStyleTabActive = 2,
    SwiftShotSettingsButtonStyleTabInactive = 3,
};

namespace swiftshot {

namespace settings_ui {

constexpr CGFloat kWindowWidth = 460.0;
constexpr CGFloat kWindowHeight = 310.0;
constexpr uint32_t kKeyCodeEscape = 0x35u;

// Discord flat dark palette.
constexpr uint32_t kColorWindowBg = 0x1E1F22u;
constexpr uint32_t kColorCardBg = 0x2B2D31u;
constexpr uint32_t kColorInputBg = 0x313338u;
constexpr uint32_t kColorHoverBg = 0x383A40u;
constexpr uint32_t kColorBorder = 0x3F4147u;
constexpr uint32_t kColorBlurple = 0x5865F2u;
constexpr uint32_t kColorBlurpleHover = 0x4752C4u;
constexpr uint32_t kColorBlurplePressed = 0x3C45A5u;
constexpr uint32_t kColorGreen = 0x57F287u;
constexpr uint32_t kColorDanger = 0xF23F43u;
constexpr uint32_t kColorTextPrimary = 0xF2F3F5u;
constexpr uint32_t kColorTextSecondary = 0x949BA4u;

NSColor* ColorFromHex(uint32_t rgb, CGFloat alpha = 1.0) {
    return [NSColor colorWithSRGBRed:static_cast<CGFloat>((rgb >> 16) & 0xFFu) / 255.0
                               green:static_cast<CGFloat>((rgb >> 8) & 0xFFu) / 255.0
                                blue:static_cast<CGFloat>(rgb & 0xFFu) / 255.0
                               alpha:alpha];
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

std::string TrimAsciiWhitespace(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size()
           && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start
           && (sv[end - 1] == ' ' || sv[end - 1] == '\t' || sv[end - 1] == '\r' || sv[end - 1] == '\n')) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string WrapLtrIsolate(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 6u);
    out.append("\xE2\x81\xA6"); // U+2066 LEFT-TO-RIGHT ISOLATE
    out.append(text.data(), text.size());
    out.append("\xE2\x81\xA9"); // U+2069 POP DIRECTIONAL ISOLATE
    return out;
}

NSTextField* MakeRtlLabel(NSRect frame, NSString* text, NSFont* font, NSColor* color, bool wraps = false) {
    NSTextField* label = [NSTextField labelWithString:(text != nil ? text : @"")];
    label.frame = frame;
    label.font = font;
    label.textColor = color;
    label.backgroundColor = [NSColor clearColor];
    label.drawsBackground = NO;
    label.bordered = NO;
    label.bezeled = NO;
    label.editable = NO;
    label.selectable = NO;
    label.alignment = NSTextAlignmentRight;
    label.baseWritingDirection = NSWritingDirectionRightToLeft;
    label.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;
    if (wraps) {
        label.usesSingleLineMode = NO;
        label.lineBreakMode = NSLineBreakByWordWrapping;
        label.maximumNumberOfLines = 0;
        if (label.cell != nil) {
            label.cell.wraps = YES;
            label.cell.scrollable = NO;
        }
    } else {
        label.usesSingleLineMode = YES;
        label.lineBreakMode = NSLineBreakByTruncatingTail;
        label.maximumNumberOfLines = 1;
        if (label.cell != nil) {
            label.cell.wraps = NO;
            label.cell.scrollable = NO;
        }
    }
    return label;
}

enum class StatusTone {
    Neutral,
    Success,
    Error,
};

} // namespace settings_ui

class SettingsWindowEventSink {
public:
    virtual ~SettingsWindowEventSink() = default;
    virtual void OnSelectTab(int tabIndex) = 0;
    virtual void OnBrowseFolder() = 0;
    virtual void OnStartupToggled(bool enabled) = 0;
    virtual void OnNotificationsToggled(bool enabled) = 0;
    virtual void OnToggleHotkeyListening() = 0;
    virtual void OnResetHotkey() = 0;
    virtual void OnSelectFormat(ImageFormat format) = 0;
    virtual void OnAutoUpdateToggled(bool enabled) = 0;
    virtual void OnUpdateActionClicked() = 0;
    virtual void OnSaveClicked() = 0;
    virtual void OnCancelClicked() = 0;
    virtual bool OnWindowShouldClose() = 0;
    virtual void OnWindowDidResignKey() = 0;
    virtual void OnWindowWillClose() = 0;
};

} // namespace swiftshot

@interface SwiftShotSettingsFlippedView : NSView
@property(nonatomic, strong) NSColor* fillColor;
@end

@implementation SwiftShotSettingsFlippedView

- (BOOL)isFlipped {
    return YES;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (self.fillColor != nil) {
        [self.fillColor setFill];
        NSRectFill(self.bounds);
    }
}

@end

@interface SwiftShotSettingsCardView : NSView
@property(nonatomic, strong) NSColor* fillColor;
@property(nonatomic, strong) NSColor* borderColor;
@property(nonatomic, assign) CGFloat cornerRadius;
@property(nonatomic, assign) CGFloat borderWidth;
@end

@implementation SwiftShotSettingsCardView

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self != nil) {
        _cornerRadius = 8.0;
        _borderWidth = 1.0;
    }
    return self;
}

- (BOOL)isFlipped {
    return YES;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect bounds = self.bounds;
    if (bounds.size.width <= 0.0 || bounds.size.height <= 0.0) {
        return;
    }

    if (self.fillColor != nil) {
        NSBezierPath* fillPath = [NSBezierPath bezierPathWithRoundedRect:bounds
                                                                 xRadius:self.cornerRadius
                                                                 yRadius:self.cornerRadius];
        [self.fillColor setFill];
        [fillPath fill];
    }

    if (self.borderColor != nil && self.borderWidth > 0.0) {
        const CGFloat inset = self.borderWidth * 0.5;
        NSRect strokeRect = NSInsetRect(bounds, inset, inset);
        const CGFloat radius = std::max<CGFloat>(0.0, self.cornerRadius - inset);
        NSBezierPath* strokePath = [NSBezierPath bezierPathWithRoundedRect:strokeRect
                                                                   xRadius:radius
                                                                   yRadius:radius];
        strokePath.lineWidth = self.borderWidth;
        [self.borderColor setStroke];
        [strokePath stroke];
    }
}

@end

@interface SwiftShotSettingsFlatButton : NSButton
@property(nonatomic, assign) SwiftShotSettingsButtonStyle buttonStyle;
@property(nonatomic, assign) CGFloat cornerRadius;
@property(nonatomic, assign) BOOL hovered;
@property(nonatomic, strong) NSTrackingArea* hoverTrackingArea;
@end

@implementation SwiftShotSettingsFlatButton

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self != nil) {
        self.bordered = NO;
        [self setButtonType:NSButtonTypeMomentaryChange];
        self.focusRingType = NSFocusRingTypeNone;
        _buttonStyle = SwiftShotSettingsButtonStyleSecondary;
        _cornerRadius = 6.0;
        _hovered = NO;
    }
    return self;
}

- (void)dealloc {
    if (self.hoverTrackingArea != nil) {
        [self removeTrackingArea:self.hoverTrackingArea];
        self.hoverTrackingArea = nil;
    }
}

- (void)setButtonStyle:(SwiftShotSettingsButtonStyle)buttonStyle {
    if (_buttonStyle != buttonStyle) {
        _buttonStyle = buttonStyle;
        [self setNeedsDisplay:YES];
    }
}

- (void)setEnabled:(BOOL)enabled {
    [super setEnabled:enabled];
    if (!enabled && self.hovered) {
        self.hovered = NO;
    }
    [self setNeedsDisplay:YES];
}

- (void)updateTrackingAreas {
    if (self.hoverTrackingArea != nil) {
        [self removeTrackingArea:self.hoverTrackingArea];
        self.hoverTrackingArea = nil;
    }
    const NSTrackingAreaOptions opts =
        NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
    self.hoverTrackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                          options:opts
                                                            owner:self
                                                         userInfo:nil];
    [self addTrackingArea:self.hoverTrackingArea];
    [super updateTrackingAreas];
}

- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    if (self.enabled) {
        self.hovered = YES;
        [self setNeedsDisplay:YES];
    }
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    if (self.hovered) {
        self.hovered = NO;
        [self setNeedsDisplay:YES];
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    using namespace swiftshot::settings_ui;
    const NSRect bounds = self.bounds;
    if (bounds.size.width <= 0.0 || bounds.size.height <= 0.0) {
        return;
    }

    const BOOL enabled = self.enabled;
    const BOOL pressed = enabled && self.cell != nil && [self.cell isHighlighted];
    const BOOL hovered = enabled && self.hovered;

    NSColor* bgColor = nil;
    NSColor* textColor = ColorFromHex(kColorTextPrimary);

    switch (self.buttonStyle) {
        case SwiftShotSettingsButtonStylePrimary:
        case SwiftShotSettingsButtonStyleTabActive:
            if (!enabled) {
                bgColor = ColorFromHex(kColorBlurple, 0.45);
                textColor = ColorFromHex(kColorTextPrimary, 0.65);
            } else if (pressed) {
                bgColor = ColorFromHex(kColorBlurplePressed);
            } else if (hovered) {
                bgColor = ColorFromHex(kColorBlurpleHover);
            } else {
                bgColor = ColorFromHex(kColorBlurple);
            }
            break;

        case SwiftShotSettingsButtonStyleSecondary:
            if (!enabled) {
                bgColor = ColorFromHex(kColorInputBg, 0.55);
                textColor = ColorFromHex(kColorTextSecondary, 0.65);
            } else if (pressed) {
                bgColor = ColorFromHex(kColorBorder);
            } else if (hovered) {
                bgColor = ColorFromHex(kColorHoverBg);
            } else {
                bgColor = ColorFromHex(kColorInputBg);
            }
            break;

        case SwiftShotSettingsButtonStyleTabInactive:
            if (pressed || hovered) {
                bgColor = ColorFromHex(kColorHoverBg);
                textColor = ColorFromHex(kColorTextPrimary);
            } else {
                bgColor = ColorFromHex(kColorCardBg);
                textColor = ColorFromHex(kColorTextSecondary);
            }
            break;
    }

    NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:bounds
                                                         xRadius:self.cornerRadius
                                                         yRadius:self.cornerRadius];
    [bgColor setFill];
    [path fill];

    if (self.buttonStyle == SwiftShotSettingsButtonStyleSecondary) {
        NSRect strokeRect = NSInsetRect(bounds, 0.5, 0.5);
        NSBezierPath* borderPath = [NSBezierPath bezierPathWithRoundedRect:strokeRect
                                                                   xRadius:std::max<CGFloat>(0.0, self.cornerRadius - 0.5)
                                                                   yRadius:std::max<CGFloat>(0.0, self.cornerRadius - 0.5)];
        borderPath.lineWidth = 1.0;
        [ColorFromHex(kColorBorder) setStroke];
        [borderPath stroke];
    }

    NSString* title = self.title != nil ? self.title : @"";
    if (title.length == 0u) {
        return;
    }

    NSMutableParagraphStyle* para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentCenter;
    para.baseWritingDirection = NSWritingDirectionRightToLeft;
    para.lineBreakMode = NSLineBreakByTruncatingTail;

    NSFont* font = self.font != nil
        ? self.font
        : [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
    NSDictionary* attrs = @{
        NSFontAttributeName: font,
        NSForegroundColorAttributeName: textColor,
        NSParagraphStyleAttributeName: para,
    };

    const NSSize textSize = [title sizeWithAttributes:attrs];
    const CGFloat padX = 8.0;
    const CGFloat textH = std::ceil(textSize.height);
    const CGFloat textY = std::floor((bounds.size.height - textH) * 0.5);
    const NSRect drawRect = NSMakeRect(padX, textY, std::max<CGFloat>(0.0, bounds.size.width - padX * 2.0), textH);
    [title drawInRect:drawRect withAttributes:attrs];
}

@end

@interface SwiftShotSettingsFormatCard : NSButton
@property(nonatomic, assign) BOOL selectedCard;
@property(nonatomic, assign) BOOL hovered;
@property(nonatomic, strong) NSTrackingArea* hoverTrackingArea;
@end

@implementation SwiftShotSettingsFormatCard

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self != nil) {
        self.bordered = NO;
        [self setButtonType:NSButtonTypeMomentaryChange];
        self.focusRingType = NSFocusRingTypeNone;
        _selectedCard = NO;
        _hovered = NO;
    }
    return self;
}

- (void)dealloc {
    if (self.hoverTrackingArea != nil) {
        [self removeTrackingArea:self.hoverTrackingArea];
        self.hoverTrackingArea = nil;
    }
}

- (void)setSelectedCard:(BOOL)selectedCard {
    if (_selectedCard != selectedCard) {
        _selectedCard = selectedCard;
        [self setNeedsDisplay:YES];
    }
}

- (void)updateTrackingAreas {
    if (self.hoverTrackingArea != nil) {
        [self removeTrackingArea:self.hoverTrackingArea];
        self.hoverTrackingArea = nil;
    }
    const NSTrackingAreaOptions opts =
        NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
    self.hoverTrackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                          options:opts
                                                            owner:self
                                                         userInfo:nil];
    [self addTrackingArea:self.hoverTrackingArea];
    [super updateTrackingAreas];
}

- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    self.hovered = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    self.hovered = NO;
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    using namespace swiftshot::settings_ui;
    const NSRect bounds = self.bounds;
    if (bounds.size.width <= 0.0 || bounds.size.height <= 0.0) {
        return;
    }

    NSColor* fillColor = self.hovered
        ? ColorFromHex(kColorHoverBg)
        : ColorFromHex(kColorCardBg);
    NSBezierPath* bgPath = [NSBezierPath bezierPathWithRoundedRect:bounds xRadius:8.0 yRadius:8.0];
    [fillColor setFill];
    [bgPath fill];

    const CGFloat borderWidth = self.selectedCard ? 1.5 : 1.0;
    const CGFloat inset = borderWidth * 0.5;
    NSRect borderRect = NSInsetRect(bounds, inset, inset);
    NSBezierPath* borderPath = [NSBezierPath bezierPathWithRoundedRect:borderRect
                                                               xRadius:8.0 - inset
                                                               yRadius:8.0 - inset];
    borderPath.lineWidth = borderWidth;
    NSColor* borderColor = self.selectedCard
        ? ColorFromHex(kColorBlurple)
        : ColorFromHex(kColorBorder);
    [borderColor setStroke];
    [borderPath stroke];

    // Radio indicator on the right (RTL leading edge).
    const CGFloat radioSize = 18.0;
    const CGFloat radioX = bounds.size.width - 14.0 - radioSize;
    const CGFloat radioY = std::floor((bounds.size.height - radioSize) * 0.5);
    const NSRect radioRect = NSMakeRect(radioX, radioY, radioSize, radioSize);
    NSBezierPath* outerCircle = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(radioRect, 1.0, 1.0)];
    outerCircle.lineWidth = 1.75;
    NSColor* radioStroke = self.selectedCard
        ? ColorFromHex(kColorBlurple)
        : ColorFromHex(kColorTextSecondary);
    [radioStroke setStroke];
    [outerCircle stroke];

    if (self.selectedCard) {
        NSBezierPath* innerDot = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(radioRect, 5.0, 5.0)];
        [ColorFromHex(kColorBlurple) setFill];
        [innerDot fill];
    }

    NSString* title = self.title != nil ? self.title : @"";
    if (title.length == 0u) {
        return;
    }

    NSMutableParagraphStyle* para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentRight;
    para.baseWritingDirection = NSWritingDirectionRightToLeft;
    para.lineBreakMode = NSLineBreakByTruncatingTail;

    NSFont* font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
    NSDictionary* attrs = @{
        NSFontAttributeName: font,
        NSForegroundColorAttributeName: ColorFromHex(kColorTextPrimary),
        NSParagraphStyleAttributeName: para,
    };

    const NSSize textSize = [title sizeWithAttributes:attrs];
    const CGFloat textH = std::ceil(textSize.height);
    const CGFloat textY = std::floor((bounds.size.height - textH) * 0.5);
    const CGFloat textX = 14.0;
    const CGFloat textW = std::max<CGFloat>(0.0, radioX - 12.0 - textX);
    [title drawInRect:NSMakeRect(textX, textY, textW, textH) withAttributes:attrs];
}

@end

@interface SwiftShotSettingsController : NSObject <NSWindowDelegate>
@property(nonatomic, assign) swiftshot::SettingsWindowEventSink* sink;
- (void)onTabClicked:(id)sender;
- (void)onBrowseClicked:(id)sender;
- (void)onStartupSwitchChanged:(id)sender;
- (void)onNotificationsSwitchChanged:(id)sender;
- (void)onHotkeyChangeClicked:(id)sender;
- (void)onHotkeyResetClicked:(id)sender;
- (void)onFormatPngClicked:(id)sender;
- (void)onFormatJpgClicked:(id)sender;
- (void)onAutoUpdateSwitchChanged:(id)sender;
- (void)onUpdateActionClicked:(id)sender;
- (void)onSaveClicked:(id)sender;
- (void)onCancelClicked:(id)sender;
@end

@implementation SwiftShotSettingsController

- (void)onTabClicked:(id)sender {
    if (self.sink != nullptr && [sender isKindOfClass:[NSControl class]]) {
        NSControl* control = sender;
        self.sink->OnSelectTab(static_cast<int>(control.tag));
    }
}

- (void)onBrowseClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnBrowseFolder();
    }
}

- (void)onStartupSwitchChanged:(id)sender {
    if (self.sink != nullptr && [sender isKindOfClass:[NSSwitch class]]) {
        NSSwitch* sw = sender;
        self.sink->OnStartupToggled(sw.state == NSControlStateValueOn);
    }
}

- (void)onNotificationsSwitchChanged:(id)sender {
    if (self.sink != nullptr && [sender isKindOfClass:[NSSwitch class]]) {
        NSSwitch* sw = sender;
        self.sink->OnNotificationsToggled(sw.state == NSControlStateValueOn);
    }
}

- (void)onHotkeyChangeClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnToggleHotkeyListening();
    }
}

- (void)onHotkeyResetClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnResetHotkey();
    }
}

- (void)onFormatPngClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnSelectFormat(swiftshot::ImageFormat::Png);
    }
}

- (void)onFormatJpgClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnSelectFormat(swiftshot::ImageFormat::Jpg);
    }
}

- (void)onAutoUpdateSwitchChanged:(id)sender {
    if (self.sink != nullptr && [sender isKindOfClass:[NSSwitch class]]) {
        NSSwitch* sw = sender;
        self.sink->OnAutoUpdateToggled(sw.state == NSControlStateValueOn);
    }
}

- (void)onUpdateActionClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnUpdateActionClicked();
    }
}

- (void)onSaveClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnSaveClicked();
    }
}

- (void)onCancelClicked:(id)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnCancelClicked();
    }
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.sink != nullptr) {
        return self.sink->OnWindowShouldClose() ? YES : NO;
    }
    return YES;
}

- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    if (self.sink != nullptr) {
        self.sink->OnWindowDidResignKey();
    }
}

- (void)windowWillClose:(NSNotification*)notification {
    (void)notification;
    if (self.sink != nullptr) {
        self.sink->OnWindowWillClose();
    }
}

@end

namespace swiftshot {

using namespace settings_ui;

struct SettingsWindowMac::Impl final : public SettingsWindowEventSink {
    AppSettings settings{};
    std::string currentVersionLabelUtf8;
    std::optional<UpdateReleaseInfo> availableUpdate;

    std::function<void(std::function<void(UpdateCheckResultMac)>)> onCheckUpdateAsync;
    std::function<void(const UpdateReleaseInfo&,
                       std::function<void(int)>,
                       std::function<void(bool, std::string)>)> onInstallUpdateAsync;
    std::function<void(bool)> onHotkeyListeningChanged;
    std::function<void(const AppSettings&)> onSaved;
    std::function<void()> onClosed;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

    NSWindow* window = nil;
    SwiftShotSettingsController* controller = nil;
    id localKeyMonitor = nil;

    std::array<SwiftShotSettingsFlatButton*, 4> tabButtons{{nil, nil, nil, nil}};
    std::array<NSView*, 4> tabViews{{nil, nil, nil, nil}};

    // Tab 0 — General
    NSTextField* saveDirField = nil;
    SwiftShotSettingsFlatButton* browseButton = nil;
    NSSwitch* startupSwitch = nil;
    NSSwitch* notificationsSwitch = nil;

    // Tab 1 — Shortcuts
    SwiftShotSettingsCardView* hotkeyReadoutCard = nil;
    NSTextField* hotkeyReadoutLabel = nil;
    NSTextField* hotkeyHintLabel = nil;
    SwiftShotSettingsFlatButton* hotkeyChangeButton = nil;
    SwiftShotSettingsFlatButton* hotkeyResetButton = nil;

    // Tab 2 — Format
    SwiftShotSettingsFormatCard* formatPngCard = nil;
    SwiftShotSettingsFormatCard* formatJpgCard = nil;

    // Tab 3 — Updates
    NSTextField* versionLabel = nil;
    NSTextField* updateStatusLabel = nil;
    SwiftShotSettingsFlatButton* updateActionButton = nil;
    NSSwitch* autoUpdateSwitch = nil;

    // Footer
    SwiftShotSettingsFlatButton* saveButton = nil;
    SwiftShotSettingsFlatButton* cancelButton = nil;

    int activeTab = 0;
    bool isOpen = false;
    bool hasCentered = false;
    bool listeningHotkey = false;
    bool modalDialogOpen = false;
    bool updateBusy = false;
    bool inWindowWillClose = false;
    bool destroying = false;

    std::string updateStatusUtf8;
    StatusTone updateStatusTone = StatusTone::Neutral;

    Impl(const AppSettings& currentSettings,
         std::string versionLabelUtf8,
         std::optional<UpdateReleaseInfo> initialUpdate,
         std::function<void(std::function<void(UpdateCheckResultMac)>)> checkAsync,
         std::function<void(const UpdateReleaseInfo&,
                            std::function<void(int)>,
                            std::function<void(bool, std::string)>)> installAsync,
         std::function<void(bool)> hotkeyListeningCb,
         std::function<void(const AppSettings&)> savedCb,
         std::function<void()> closedCb)
        : settings(currentSettings)
        , currentVersionLabelUtf8(std::move(versionLabelUtf8))
        , availableUpdate(std::move(initialUpdate))
        , onCheckUpdateAsync(std::move(checkAsync))
        , onInstallUpdateAsync(std::move(installAsync))
        , onHotkeyListeningChanged(std::move(hotkeyListeningCb))
        , onSaved(std::move(savedCb))
        , onClosed(std::move(closedCb)) {
        if (availableUpdate.has_value()) {
            updateStatusUtf8 = "تحديث متاح: " + WrapLtrIsolate(availableUpdate->tagName);
            updateStatusTone = StatusTone::Success;
        } else {
            updateStatusUtf8 = "جاهز للتحقق من التحديثات";
            updateStatusTone = StatusTone::Neutral;
        }
    }

    ~Impl() override {
        Teardown();
    }

    void Teardown() {
        destroying = true;
        alive->store(false, std::memory_order_release);
        onClosed = nullptr;
        onSaved = nullptr;

        SetListeningHotkey(false);
        onHotkeyListeningChanged = nullptr;

        if (controller != nil) {
            controller.sink = nullptr;
        }

        auto detachControl = [](NSControl* ctrl) {
            if (ctrl != nil) {
                ctrl.target = nil;
                ctrl.action = nil;
            }
        };
        for (SwiftShotSettingsFlatButton* btn : tabButtons) {
            detachControl(btn);
        }
        detachControl(browseButton);
        detachControl(startupSwitch);
        detachControl(notificationsSwitch);
        detachControl(hotkeyChangeButton);
        detachControl(hotkeyResetButton);
        detachControl(formatPngCard);
        detachControl(formatJpgCard);
        detachControl(updateActionButton);
        detachControl(autoUpdateSwitch);
        detachControl(saveButton);
        detachControl(cancelButton);

        if (window != nil) {
            window.delegate = nil;
            if (window.attachedSheet != nil) {
                [window endSheet:window.attachedSheet returnCode:NSModalResponseCancel];
            }
            if (isOpen && !inWindowWillClose) {
                [window orderOut:nil];
                [window close];
            }
            window = nil;
        }

        controller = nil;
        isOpen = false;
        modalDialogOpen = false;
    }

    void BuildWindowIfNeeded() {
        if (window != nil) {
            return;
        }

        controller = [[SwiftShotSettingsController alloc] init];
        controller.sink = this;

        const NSRect contentRect = NSMakeRect(0.0, 0.0, kWindowWidth, kWindowHeight);
        const NSWindowStyleMask styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable;
        window = [[NSWindow alloc] initWithContentRect:contentRect
                                             styleMask:styleMask
                                               backing:NSBackingStoreBuffered
                                                 defer:NO];
        window.releasedWhenClosed = NO;
        window.title = @"إعدادات SwiftShot";
        window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        window.backgroundColor = ColorFromHex(kColorWindowBg);
        window.titlebarAppearsTransparent = YES;
        window.delegate = controller;

        SwiftShotSettingsFlippedView* root = [[SwiftShotSettingsFlippedView alloc] initWithFrame:contentRect];
        root.fillColor = ColorFromHex(kColorWindowBg);
        root.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;
        window.contentView = root;

        // Top 4-tab bar (right-to-left: عام | الاختصارات | الصيغة | التحديث).
        SwiftShotSettingsCardView* tabBar =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(16.0, 14.0, 428.0, 34.0)];
        tabBar.fillColor = ColorFromHex(kColorCardBg);
        tabBar.borderColor = ColorFromHex(kColorBorder);
        tabBar.cornerRadius = 8.0;
        tabBar.borderWidth = 1.0;
        [root addSubview:tabBar];

        const std::array<NSString*, 4> tabTitles = {{
            @"عام",
            @"الاختصارات",
            @"الصيغة",
            @"التحديث",
        }};
        // Right-to-left x positions inside 428pt bar: 4pt margins, 4pt gaps, 102pt each.
        const std::array<CGFloat, 4> tabX = {{322.0, 216.0, 110.0, 4.0}};
        for (size_t i = 0; i < 4u; ++i) {
            SwiftShotSettingsFlatButton* btn =
                [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(tabX[i], 3.0, 102.0, 28.0)];
            btn.title = tabTitles[i];
            btn.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
            btn.cornerRadius = 6.0;
            btn.tag = static_cast<NSInteger>(i);
            btn.target = controller;
            btn.action = @selector(onTabClicked:);
            [tabBar addSubview:btn];
            tabButtons[i] = btn;
        }

        // Content container (190pt tall between top bar and footer).
        const NSRect paneRect = NSMakeRect(16.0, 60.0, 428.0, 190.0);
        BuildGeneralTab(root, paneRect);
        BuildShortcutsTab(root, paneRect);
        BuildFormatTab(root, paneRect);
        BuildUpdatesTab(root, paneRect);

        // Footer divider & RTL-aligned action buttons.
        SwiftShotSettingsCardView* divider =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(16.0, 256.0, 428.0, 1.0)];
        divider.fillColor = ColorFromHex(kColorHoverBg);
        divider.borderColor = nil;
        divider.cornerRadius = 0.0;
        divider.borderWidth = 0.0;
        [root addSubview:divider];

        saveButton = [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(16.0, 266.0, 88.0, 32.0)];
        saveButton.title = @"حفظ";
        saveButton.font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
        saveButton.buttonStyle = SwiftShotSettingsButtonStylePrimary;
        saveButton.target = controller;
        saveButton.action = @selector(onSaveClicked:);
        [root addSubview:saveButton];

        cancelButton = [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(112.0, 266.0, 78.0, 32.0)];
        cancelButton.title = @"إلغاء";
        cancelButton.font = [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium];
        cancelButton.buttonStyle = SwiftShotSettingsButtonStyleSecondary;
        cancelButton.target = controller;
        cancelButton.action = @selector(onCancelClicked:);
        [root addSubview:cancelButton];

        SyncControlsFromState();
        ApplyActiveTabUi();
    }

    void BuildGeneralTab(NSView* root, NSRect paneRect) {
        SwiftShotSettingsFlippedView* pane = [[SwiftShotSettingsFlippedView alloc] initWithFrame:paneRect];
        pane.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;

        // Card 1: Default Save Directory
        SwiftShotSettingsCardView* dirCard =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 428.0, 76.0)];
        dirCard.fillColor = ColorFromHex(kColorCardBg);
        dirCard.borderColor = ColorFromHex(kColorBorder);
        [pane addSubview:dirCard];

        NSTextField* dirLabel = MakeRtlLabel(
            NSMakeRect(12.0, 10.0, 404.0, 18.0),
            @"مجلد الحفظ الافتراضي",
            [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium],
            ColorFromHex(kColorTextSecondary));
        [dirCard addSubview:dirLabel];

        browseButton = [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(12.0, 34.0, 82.0, 30.0)];
        browseButton.title = @"استعراض";
        browseButton.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
        browseButton.buttonStyle = SwiftShotSettingsButtonStyleSecondary;
        browseButton.target = controller;
        browseButton.action = @selector(onBrowseClicked:);
        [dirCard addSubview:browseButton];

        SwiftShotSettingsCardView* inputBox =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(102.0, 34.0, 314.0, 30.0)];
        inputBox.fillColor = ColorFromHex(kColorInputBg);
        inputBox.borderColor = ColorFromHex(kColorBorder);
        inputBox.cornerRadius = 6.0;
        [dirCard addSubview:inputBox];

        saveDirField = [[NSTextField alloc] initWithFrame:NSMakeRect(8.0, 5.0, 298.0, 20.0)];
        saveDirField.editable = YES;
        saveDirField.selectable = YES;
        saveDirField.bordered = NO;
        saveDirField.bezeled = NO;
        saveDirField.drawsBackground = YES;
        saveDirField.backgroundColor = ColorFromHex(kColorInputBg);
        saveDirField.textColor = ColorFromHex(kColorTextPrimary);
        saveDirField.focusRingType = NSFocusRingTypeNone;
        saveDirField.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightRegular];
        saveDirField.usesSingleLineMode = YES;
        saveDirField.baseWritingDirection = NSWritingDirectionLeftToRight;
        saveDirField.alignment = NSTextAlignmentLeft;
        saveDirField.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionLeftToRight;
        if (saveDirField.cell != nil) {
            saveDirField.cell.scrollable = YES;
            saveDirField.cell.wraps = NO;
        }
        [inputBox addSubview:saveDirField];

        // Card 2: Launch at login toggle
        SwiftShotSettingsCardView* startupCard =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(0.0, 86.0, 428.0, 44.0)];
        startupCard.fillColor = ColorFromHex(kColorCardBg);
        startupCard.borderColor = ColorFromHex(kColorBorder);
        [pane addSubview:startupCard];

        NSTextField* startupLabel = MakeRtlLabel(
            NSMakeRect(66.0, 12.0, 348.0, 20.0),
            @"التشغيل تلقائياً مع macOS",
            [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium],
            ColorFromHex(kColorTextPrimary));
        [startupCard addSubview:startupLabel];

        startupSwitch = [[NSSwitch alloc] initWithFrame:NSZeroRect];
        [startupSwitch sizeToFit];
        startupSwitch.frame = NSMakeRect(
            14.0,
            std::floor((44.0 - startupSwitch.frame.size.height) * 0.5),
            startupSwitch.frame.size.width,
            startupSwitch.frame.size.height);
        startupSwitch.target = controller;
        startupSwitch.action = @selector(onStartupSwitchChanged:);
        [startupCard addSubview:startupSwitch];

        // Card 3: Notifications toggle
        SwiftShotSettingsCardView* notifCard =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(0.0, 138.0, 428.0, 44.0)];
        notifCard.fillColor = ColorFromHex(kColorCardBg);
        notifCard.borderColor = ColorFromHex(kColorBorder);
        [pane addSubview:notifCard];

        NSTextField* notifLabel = MakeRtlLabel(
            NSMakeRect(66.0, 12.0, 348.0, 20.0),
            @"إظهار الإشعارات",
            [NSFont systemFontOfSize:13.0 weight:NSFontWeightMedium],
            ColorFromHex(kColorTextPrimary));
        [notifCard addSubview:notifLabel];

        notificationsSwitch = [[NSSwitch alloc] initWithFrame:NSZeroRect];
        [notificationsSwitch sizeToFit];
        notificationsSwitch.frame = NSMakeRect(
            14.0,
            std::floor((44.0 - notificationsSwitch.frame.size.height) * 0.5),
            notificationsSwitch.frame.size.width,
            notificationsSwitch.frame.size.height);
        notificationsSwitch.target = controller;
        notificationsSwitch.action = @selector(onNotificationsSwitchChanged:);
        [notifCard addSubview:notificationsSwitch];

        [root addSubview:pane];
        tabViews[0] = pane;
    }

    void BuildShortcutsTab(NSView* root, NSRect paneRect) {
        SwiftShotSettingsFlippedView* pane = [[SwiftShotSettingsFlippedView alloc] initWithFrame:paneRect];
        pane.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;

        SwiftShotSettingsCardView* card =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 428.0, 118.0)];
        card.fillColor = ColorFromHex(kColorCardBg);
        card.borderColor = ColorFromHex(kColorBorder);
        [pane addSubview:card];

        NSTextField* titleLabel = MakeRtlLabel(
            NSMakeRect(14.0, 12.0, 400.0, 18.0),
            @"اختصار الالتقاط",
            [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium],
            ColorFromHex(kColorTextSecondary));
        [card addSubview:titleLabel];

        hotkeyReadoutCard =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(14.0, 36.0, 400.0, 42.0)];
        hotkeyReadoutCard.fillColor = ColorFromHex(kColorInputBg);
        hotkeyReadoutCard.borderColor = ColorFromHex(kColorBorder);
        hotkeyReadoutCard.cornerRadius = 8.0;
        hotkeyReadoutCard.borderWidth = 1.0;
        [card addSubview:hotkeyReadoutCard];

        hotkeyReadoutLabel = [NSTextField labelWithString:@""];
        hotkeyReadoutLabel.frame = NSMakeRect(12.0, 9.0, 376.0, 24.0);
        hotkeyReadoutLabel.font = [NSFont monospacedSystemFontOfSize:16.0 weight:NSFontWeightBold];
        hotkeyReadoutLabel.textColor = ColorFromHex(kColorTextPrimary);
        hotkeyReadoutLabel.backgroundColor = [NSColor clearColor];
        hotkeyReadoutLabel.drawsBackground = NO;
        hotkeyReadoutLabel.bordered = NO;
        hotkeyReadoutLabel.editable = NO;
        hotkeyReadoutLabel.selectable = NO;
        hotkeyReadoutLabel.alignment = NSTextAlignmentCenter;
        hotkeyReadoutLabel.baseWritingDirection = NSWritingDirectionLeftToRight;
        [hotkeyReadoutCard addSubview:hotkeyReadoutLabel];

        hotkeyHintLabel = MakeRtlLabel(
            NSMakeRect(14.0, 84.0, 400.0, 28.0),
            @"",
            [NSFont systemFontOfSize:11.0 weight:NSFontWeightRegular],
            ColorFromHex(kColorTextSecondary),
            true);
        [card addSubview:hotkeyHintLabel];

        // Action row (RTL: main change button on right, reset on left).
        hotkeyChangeButton =
            [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(176.0, 130.0, 252.0, 34.0)];
        hotkeyChangeButton.title = @"تغيير الاختصار";
        hotkeyChangeButton.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
        hotkeyChangeButton.buttonStyle = SwiftShotSettingsButtonStyleSecondary;
        hotkeyChangeButton.target = controller;
        hotkeyChangeButton.action = @selector(onHotkeyChangeClicked:);
        [pane addSubview:hotkeyChangeButton];

        hotkeyResetButton =
            [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(0.0, 130.0, 166.0, 34.0)];
        hotkeyResetButton.title = @"استعادة الافتراضي";
        hotkeyResetButton.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
        hotkeyResetButton.buttonStyle = SwiftShotSettingsButtonStyleSecondary;
        hotkeyResetButton.target = controller;
        hotkeyResetButton.action = @selector(onHotkeyResetClicked:);
        [pane addSubview:hotkeyResetButton];

        [root addSubview:pane];
        tabViews[1] = pane;
    }

    void BuildFormatTab(NSView* root, NSRect paneRect) {
        SwiftShotSettingsFlippedView* pane = [[SwiftShotSettingsFlippedView alloc] initWithFrame:paneRect];
        pane.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;

        formatPngCard =
            [[SwiftShotSettingsFormatCard alloc] initWithFrame:NSMakeRect(0.0, 0.0, 428.0, 58.0)];
        formatPngCard.title = @"\u2066PNG\u2069 — جودة كاملة بدون فقد";
        formatPngCard.target = controller;
        formatPngCard.action = @selector(onFormatPngClicked:);
        [pane addSubview:formatPngCard];

        formatJpgCard =
            [[SwiftShotSettingsFormatCard alloc] initWithFrame:NSMakeRect(0.0, 70.0, 428.0, 58.0)];
        formatJpgCard.title = @"\u2066JPG\u2069 — حجم ملف أصغر";
        formatJpgCard.target = controller;
        formatJpgCard.action = @selector(onFormatJpgClicked:);
        [pane addSubview:formatJpgCard];

        NSTextField* exifNote = MakeRtlLabel(
            NSMakeRect(4.0, 142.0, 420.0, 24.0),
            @"تُحفظ الصور بلا بيانات وصفية (\u2066EXIF\u2069).",
            [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular],
            ColorFromHex(kColorTextSecondary),
            true);
        [pane addSubview:exifNote];

        [root addSubview:pane];
        tabViews[2] = pane;
    }

    void BuildUpdatesTab(NSView* root, NSRect paneRect) {
        SwiftShotSettingsFlippedView* pane = [[SwiftShotSettingsFlippedView alloc] initWithFrame:paneRect];
        pane.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;

        // Card 1: Current version, status line, and check/install action button.
        SwiftShotSettingsCardView* updateCard =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(0.0, 0.0, 428.0, 82.0)];
        updateCard.fillColor = ColorFromHex(kColorCardBg);
        updateCard.borderColor = ColorFromHex(kColorBorder);
        [pane addSubview:updateCard];

        const std::string versionText = currentVersionLabelUtf8.empty()
            ? std::string("الإصدار —")
            : ("الإصدار " + WrapLtrIsolate(currentVersionLabelUtf8));
        versionLabel = MakeRtlLabel(
            NSMakeRect(184.0, 12.0, 230.0, 20.0),
            NsStringFromUtf8(versionText),
            [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold],
            ColorFromHex(kColorTextPrimary));
        [updateCard addSubview:versionLabel];

        updateStatusLabel = MakeRtlLabel(
            NSMakeRect(184.0, 36.0, 230.0, 36.0),
            @"",
            [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular],
            ColorFromHex(kColorTextSecondary),
            true);
        [updateCard addSubview:updateStatusLabel];

        updateActionButton =
            [[SwiftShotSettingsFlatButton alloc] initWithFrame:NSMakeRect(12.0, 24.0, 162.0, 34.0)];
        updateActionButton.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightSemibold];
        updateActionButton.target = controller;
        updateActionButton.action = @selector(onUpdateActionClicked:);
        [updateCard addSubview:updateActionButton];

        // Card 2: Auto-update on startup toggle.
        SwiftShotSettingsCardView* autoUpdateCard =
            [[SwiftShotSettingsCardView alloc] initWithFrame:NSMakeRect(0.0, 90.0, 428.0, 42.0)];
        autoUpdateCard.fillColor = ColorFromHex(kColorCardBg);
        autoUpdateCard.borderColor = ColorFromHex(kColorBorder);
        [pane addSubview:autoUpdateCard];

        NSTextField* autoUpdateLabel = MakeRtlLabel(
            NSMakeRect(66.0, 11.0, 348.0, 20.0),
            @"التحقق تلقائياً من التحديثات عند التشغيل",
            [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium],
            ColorFromHex(kColorTextPrimary));
        [autoUpdateCard addSubview:autoUpdateLabel];

        autoUpdateSwitch = [[NSSwitch alloc] initWithFrame:NSZeroRect];
        [autoUpdateSwitch sizeToFit];
        autoUpdateSwitch.frame = NSMakeRect(
            14.0,
            std::floor((42.0 - autoUpdateSwitch.frame.size.height) * 0.5),
            autoUpdateSwitch.frame.size.width,
            autoUpdateSwitch.frame.size.height);
        autoUpdateSwitch.target = controller;
        autoUpdateSwitch.action = @selector(onAutoUpdateSwitchChanged:);
        [autoUpdateCard addSubview:autoUpdateSwitch];

        // Inline Screen Recording re-grant reminder for unsigned macOS updates.
        NSTextField* permissionNote = MakeRtlLabel(
            NSMakeRect(4.0, 138.0, 420.0, 50.0),
            @"ملاحظة: بعد تحديث النسخة غير الموقّعة قد يطلب macOS إعادة تفعيل صلاحية تسجيل الشاشة "
            @"(بحذف SwiftShot بـ \u2066(-)\u2069 وإضافته مجددًا).",
            [NSFont systemFontOfSize:11.0 weight:NSFontWeightRegular],
            ColorFromHex(kColorTextSecondary),
            true);
        [pane addSubview:permissionNote];

        [root addSubview:pane];
        tabViews[3] = pane;
    }

    void SyncControlsFromState() {
        if (saveDirField != nil) {
            saveDirField.stringValue = NsStringFromUtf8(WideToUtf8(settings.saveDirectory));
        }
        if (startupSwitch != nil) {
            startupSwitch.state = settings.startWithWindows ? NSControlStateValueOn : NSControlStateValueOff;
        }
        if (notificationsSwitch != nil) {
            notificationsSwitch.state = settings.showNotifications ? NSControlStateValueOn : NSControlStateValueOff;
        }
        if (autoUpdateSwitch != nil) {
            autoUpdateSwitch.state = settings.autoUpdateOnStartup ? NSControlStateValueOn : NSControlStateValueOff;
        }
        RefreshHotkeyUi(false);
        RefreshFormatUi();
        RefreshUpdateUi();
    }

    void ApplyActiveTabUi() {
        for (size_t i = 0; i < 4u; ++i) {
            const bool active = (static_cast<int>(i) == activeTab);
            if (tabButtons[i] != nil) {
                tabButtons[i].buttonStyle = active
                    ? SwiftShotSettingsButtonStyleTabActive
                    : SwiftShotSettingsButtonStyleTabInactive;
            }
            if (tabViews[i] != nil) {
                tabViews[i].hidden = active ? NO : YES;
            }
        }
    }

    void RefreshHotkeyUi(bool showInvalidHint) {
        if (hotkeyReadoutLabel != nil) {
            const std::string formatted = GlobalHotkeyMac::FormatHotkeyUtf8(
                settings.hotkeyModifiers, settings.hotkeyVirtualKey);
            hotkeyReadoutLabel.stringValue = NsStringFromUtf8(formatted);
        }
        if (hotkeyReadoutCard != nil) {
            hotkeyReadoutCard.borderColor = listeningHotkey
                ? ColorFromHex(kColorBlurple)
                : ColorFromHex(kColorBorder);
            hotkeyReadoutCard.borderWidth = listeningHotkey ? 1.5 : 1.0;
            [hotkeyReadoutCard setNeedsDisplay:YES];
        }
        if (hotkeyChangeButton != nil) {
            hotkeyChangeButton.title = listeningHotkey ? @"اضغط الاختصار المطلوب..." : @"تغيير الاختصار";
            hotkeyChangeButton.buttonStyle = listeningHotkey
                ? SwiftShotSettingsButtonStylePrimary
                : SwiftShotSettingsButtonStyleSecondary;
        }
        if (hotkeyHintLabel != nil) {
            if (showInvalidHint) {
                hotkeyHintLabel.stringValue =
                    @"استخدم مفتاح تعديل (⌘ أو ⌥ أو ⇧ أو ⌃) أو مفاتيح \u2066F1–F12\u2069";
                hotkeyHintLabel.textColor = ColorFromHex(kColorDanger);
            } else if (listeningHotkey) {
                hotkeyHintLabel.stringValue = @"اضغط الاختصار المطلوب، أو \u2066Esc\u2069 للإلغاء";
                hotkeyHintLabel.textColor = ColorFromHex(kColorTextSecondary);
            } else {
                hotkeyHintLabel.stringValue = @"يدعم مفاتيح التعديل ومفاتيح \u2066F1–F12\u2069";
                hotkeyHintLabel.textColor = ColorFromHex(kColorTextSecondary);
            }
        }
    }

    void RefreshFormatUi() {
        if (formatPngCard != nil) {
            formatPngCard.selectedCard = (settings.defaultFormat == ImageFormat::Png) ? YES : NO;
        }
        if (formatJpgCard != nil) {
            formatJpgCard.selectedCard = (settings.defaultFormat == ImageFormat::Jpg) ? YES : NO;
        }
    }

    void RefreshUpdateUi() {
        if (updateStatusLabel != nil) {
            updateStatusLabel.stringValue = NsStringFromUtf8(updateStatusUtf8);
            switch (updateStatusTone) {
                case StatusTone::Neutral:
                    updateStatusLabel.textColor = ColorFromHex(kColorTextSecondary);
                    break;
                case StatusTone::Success:
                    updateStatusLabel.textColor = ColorFromHex(kColorGreen);
                    break;
                case StatusTone::Error:
                    updateStatusLabel.textColor = ColorFromHex(kColorDanger);
                    break;
            }
        }
        if (updateActionButton != nil) {
            const bool hasUpdate = availableUpdate.has_value();
            updateActionButton.title = hasUpdate ? @"تثبيت التحديث" : @"التحقق من التحديثات";
            updateActionButton.buttonStyle = hasUpdate
                ? SwiftShotSettingsButtonStylePrimary
                : SwiftShotSettingsButtonStyleSecondary;
            updateActionButton.enabled = updateBusy ? NO : YES;
        }
    }

    void SetListeningHotkey(bool listening) {
        if (listening) {
            if (listeningHotkey || !isOpen || window == nil) {
                return;
            }
            listeningHotkey = true;
            [window makeFirstResponder:nil];
            auto aliveRef = alive;
            if (onHotkeyListeningChanged) {
                onHotkeyListeningChanged(true);
            }
            if (!aliveRef->load(std::memory_order_acquire) || !listeningHotkey) {
                return;
            }

            Impl* rawSelf = this;
            localKeyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                                    handler:^NSEvent*(NSEvent* event) {
                if (!aliveRef->load(std::memory_order_acquire)) {
                    return event;
                }
                return rawSelf->HandleListeningKeyDown(event);
            }];
            RefreshHotkeyUi(false);
            return;
        }

        if (localKeyMonitor != nil) {
            [NSEvent removeMonitor:localKeyMonitor];
            localKeyMonitor = nil;
        }
        if (listeningHotkey) {
            listeningHotkey = false;
            RefreshHotkeyUi(false);
            if (onHotkeyListeningChanged) {
                onHotkeyListeningChanged(false);
            }
        }
    }

    NSEvent* HandleListeningKeyDown(NSEvent* event) {
        if (!listeningHotkey || event == nil) {
            return event;
        }
        if (event.window != nil && window != nil && event.window != window) {
            return event;
        }
        if (event.isARepeat) {
            return nil;
        }

        const uint32_t keyCode = static_cast<uint32_t>(event.keyCode);
        if (keyCode == kKeyCodeEscape) {
            SetListeningHotkey(false);
            return nil;
        }

        const NSEventModifierFlags flags =
            event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
        uint32_t mods = 0u;
        if ((flags & NSEventModifierFlagOption) != 0u) {
            mods |= AppSettings::kModAlt;
        }
        if ((flags & NSEventModifierFlagControl) != 0u) {
            mods |= AppSettings::kModCtrl;
        }
        if ((flags & NSEventModifierFlagShift) != 0u) {
            mods |= AppSettings::kModShift;
        }
        if ((flags & NSEventModifierFlagCommand) != 0u) {
            mods |= AppSettings::kModSuper;
        }

        if (GlobalHotkeyMac::IsValidHotkey(mods, keyCode)) {
            settings.hotkeyModifiers = mods;
            settings.hotkeyVirtualKey = keyCode;
            SetListeningHotkey(false);
            return nil;
        }

        RefreshHotkeyUi(true);
        return nil;
    }

    void ApplyAvailableUpdateOnMain(std::optional<UpdateReleaseInfo> release) {
        if (updateBusy) {
            return;
        }
        availableUpdate = std::move(release);
        if (availableUpdate.has_value()) {
            updateStatusUtf8 = "تحديث متاح: " + WrapLtrIsolate(availableUpdate->tagName);
            updateStatusTone = StatusTone::Success;
        } else {
            updateStatusUtf8 = "أنت على أحدث إصدار";
            updateStatusTone = StatusTone::Success;
        }
        if (window != nil) {
            RefreshUpdateUi();
        }
    }

    void OnUpdateCheckDoneOnMain(const UpdateCheckResultMac& result) {
        updateBusy = false;
        switch (result.status) {
            case UpdateCheckStatusMac::UpToDate:
                availableUpdate.reset();
                updateStatusUtf8 = "أنت على أحدث إصدار";
                updateStatusTone = StatusTone::Success;
                break;

            case UpdateCheckStatusMac::UpdateAvailable:
                if (result.release.has_value()) {
                    availableUpdate = result.release;
                    updateStatusUtf8 = "تحديث متاح: " + WrapLtrIsolate(availableUpdate->tagName);
                    updateStatusTone = StatusTone::Success;
                } else {
                    availableUpdate.reset();
                    updateStatusUtf8 = "تعذّر قراءة بيانات التحديث";
                    updateStatusTone = StatusTone::Error;
                }
                break;

            case UpdateCheckStatusMac::Error:
                updateStatusUtf8 = !result.errorMessageUtf8.empty()
                    ? result.errorMessageUtf8
                    : std::string("تعذّر التحقق من التحديثات");
                updateStatusTone = StatusTone::Error;
                break;
        }
        RefreshUpdateUi();
    }

    void OnUpdateProgressOnMain(int percent) {
        if (!updateBusy) {
            return;
        }
        const int clamped = std::clamp(percent, 0, 100);
        updateStatusUtf8 = "جاري التنزيل والتحقق... " + WrapLtrIsolate(std::to_string(clamped) + "%");
        updateStatusTone = StatusTone::Success;
        RefreshUpdateUi();
    }

    void OnUpdateInstallDoneOnMain(bool ok, const std::string& messageUtf8) {
        if (ok) {
            const bool isCancel = (messageUtf8.rfind("تحديث متاح:", 0) == 0);
            const bool isDmgOpened =
                (messageUtf8.find("حُفظ ملف التحديث وفُتح") != std::string::npos) ||
                (messageUtf8.find("فُتح ملف التحديث") != std::string::npos);
            const bool isOtherUpdateBusy =
                (messageUtf8.find("عملية تحديث أخرى قيد التنفيذ") != std::string::npos);
            const bool isWillRelaunch = !isCancel && !isDmgOpened && !isOtherUpdateBusy;

            // Keep updateActionButton disabled during the 0.2s pre-terminate relaunch window;
            // re-enable cleanly on Cancel, DMG fallback, or another in-flight update.
            updateBusy = isWillRelaunch;
            updateStatusUtf8 = !messageUtf8.empty()
                ? messageUtf8
                : std::string("التحديث جاهز؛ يُعاد تشغيل التطبيق...");
            updateStatusTone = isOtherUpdateBusy ? StatusTone::Neutral : StatusTone::Success;
        } else {
            updateBusy = false;
            updateStatusUtf8 = !messageUtf8.empty()
                ? messageUtf8
                : std::string("تعذّر تثبيت التحديث");
            updateStatusTone = StatusTone::Error;
        }
        RefreshUpdateUi();
    }

    void Show() {
        if (isOpen && window != nil) {
            FocusIfOpen();
            return;
        }

        BuildWindowIfNeeded();
        SyncControlsFromState();
        ApplyActiveTabUi();

        if (!hasCentered) {
            [window center];
            hasCentered = true;
        }

        isOpen = true;
        [NSApp activate];
        [window makeKeyAndOrderFront:nil];
    }

    void FocusIfOpen() {
        if (!isOpen || window == nil) {
            return;
        }
        [NSApp activate];
        [window makeKeyAndOrderFront:nil];
    }

    // SettingsWindowEventSink overrides:
    void OnSelectTab(int tabIndex) override {
        if (tabIndex < 0 || tabIndex >= 4) {
            return;
        }
        SetListeningHotkey(false);
        if (window != nil) {
            [window makeFirstResponder:nil];
        }
        activeTab = tabIndex;
        ApplyActiveTabUi();
    }

    void OnBrowseFolder() override {
        if (modalDialogOpen || !isOpen || window == nil) {
            return;
        }
        SetListeningHotkey(false);
        [window makeFirstResponder:nil];

        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        panel.title = @"اختر مجلد الحفظ الافتراضي";
        panel.prompt = @"اختيار";
        panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];

        std::string startDirUtf8 = TrimAsciiWhitespace(Utf8FromNsString(saveDirField.stringValue));
        if (startDirUtf8.empty()) {
            startDirUtf8 = WideToUtf8(settings.saveDirectory);
        }
        if (!startDirUtf8.empty()) {
            NSString* nsDir = NsStringFromUtf8(startDirUtf8);
            BOOL isDir = NO;
            if ([[NSFileManager defaultManager] fileExistsAtPath:nsDir isDirectory:&isDir] && isDir) {
                panel.directoryURL = [NSURL fileURLWithPath:nsDir isDirectory:YES];
            }
        }

        modalDialogOpen = true;
        auto aliveRef = alive;
        Impl* rawSelf = this;
        __weak NSOpenPanel* weakPanel = panel;
        [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
            if (!aliveRef->load(std::memory_order_acquire)) {
                return;
            }
            rawSelf->modalDialogOpen = false;
            NSOpenPanel* strongPanel = weakPanel;
            if (response == NSModalResponseOK && strongPanel != nil && strongPanel.URL != nil && strongPanel.URL.path != nil) {
                const std::string chosenUtf8 = Utf8FromNsString(strongPanel.URL.path);
                if (!chosenUtf8.empty()) {
                    rawSelf->settings.saveDirectory = Utf8ToWide(chosenUtf8);
                    if (rawSelf->saveDirField != nil) {
                        rawSelf->saveDirField.stringValue = NsStringFromUtf8(chosenUtf8);
                    }
                }
            }
        }];
    }

    void OnStartupToggled(bool enabled) override {
        settings.startWithWindows = enabled;
    }

    void OnNotificationsToggled(bool enabled) override {
        settings.showNotifications = enabled;
    }

    void OnToggleHotkeyListening() override {
        SetListeningHotkey(!listeningHotkey);
    }

    void OnResetHotkey() override {
        SetListeningHotkey(false);
        settings.hotkeyModifiers = AppSettings::kDefaultHotkeyModifiers;
        settings.hotkeyVirtualKey = AppSettings::kDefaultHotkeyVirtualKey;
        RefreshHotkeyUi(false);
    }

    void OnSelectFormat(ImageFormat format) override {
        settings.defaultFormat = format;
        RefreshFormatUi();
    }

    void OnAutoUpdateToggled(bool enabled) override {
        settings.autoUpdateOnStartup = enabled;
    }

    void OnUpdateActionClicked() override {
        if (updateBusy) {
            return;
        }

        auto aliveRef = alive;
        Impl* rawSelf = this;

        if (availableUpdate.has_value()) {
            if (!onInstallUpdateAsync) {
                return;
            }
            updateBusy = true;
            updateStatusUtf8 = "بانتظار التأكيد...";
            updateStatusTone = StatusTone::Neutral;
            RefreshUpdateUi();

            const UpdateReleaseInfo releaseCopy = *availableUpdate;
            auto installFn = onInstallUpdateAsync;
            auto onProgress = [aliveRef, rawSelf](int percent) {
                const int clamped = std::clamp(percent, 0, 100);
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (!aliveRef->load(std::memory_order_acquire)) {
                        return;
                    }
                    rawSelf->OnUpdateProgressOnMain(clamped);
                });
            };
            auto onDone = [aliveRef, rawSelf](bool ok, std::string messageUtf8) {
                const std::string msgCopy = std::move(messageUtf8);
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (!aliveRef->load(std::memory_order_acquire)) {
                        return;
                    }
                    rawSelf->OnUpdateInstallDoneOnMain(ok, msgCopy);
                });
            };
            installFn(releaseCopy, std::move(onProgress), std::move(onDone));
            return;
        }

        if (!onCheckUpdateAsync) {
            return;
        }
        updateBusy = true;
        updateStatusUtf8 = "جاري التحقق من التحديثات...";
        updateStatusTone = StatusTone::Neutral;
        RefreshUpdateUi();

        auto checkFn = onCheckUpdateAsync;
        auto onDone = [aliveRef, rawSelf](UpdateCheckResultMac result) {
            const UpdateCheckResultMac resultCopy = std::move(result);
            dispatch_async(dispatch_get_main_queue(), ^{
                if (!aliveRef->load(std::memory_order_acquire)) {
                    return;
                }
                rawSelf->OnUpdateCheckDoneOnMain(resultCopy);
            });
        };
        checkFn(std::move(onDone));
    }

    void OnSaveClicked() override {
        if (modalDialogOpen) {
            return;
        }
        SetListeningHotkey(false);
        if (window != nil) {
            [window makeFirstResponder:nil];
        }

        if (saveDirField != nil) {
            const std::string trimmed = TrimAsciiWhitespace(Utf8FromNsString(saveDirField.stringValue));
            if (!trimmed.empty()) {
                settings.saveDirectory = Utf8ToWide(trimmed);
            }
        }
        if (startupSwitch != nil) {
            settings.startWithWindows = (startupSwitch.state == NSControlStateValueOn);
        }
        if (notificationsSwitch != nil) {
            settings.showNotifications = (notificationsSwitch.state == NSControlStateValueOn);
        }
        if (autoUpdateSwitch != nil) {
            settings.autoUpdateOnStartup = (autoUpdateSwitch.state == NSControlStateValueOn);
        }

        auto aliveRef = alive;
        const AppSettings savedCopy = settings;
        auto savedCb = onSaved;
        if (savedCb) {
            savedCb(savedCopy);
        }
        if (!aliveRef->load(std::memory_order_acquire)) {
            return;
        }
        if (window != nil) {
            [window close];
        }
    }

    void OnCancelClicked() override {
        if (modalDialogOpen) {
            return;
        }
        SetListeningHotkey(false);
        if (window != nil) {
            [window close];
        }
    }

    bool OnWindowShouldClose() override {
        if (modalDialogOpen) {
            return false;
        }
        return true;
    }

    void OnWindowDidResignKey() override {
        SetListeningHotkey(false);
    }

    void OnWindowWillClose() override {
        SetListeningHotkey(false);
        isOpen = false;
        if (destroying) {
            return;
        }
        auto closedCb = onClosed;
        if (closedCb) {
            auto aliveRef = alive;
            inWindowWillClose = true;
            closedCb(); // May destroy SettingsWindowMac immediately; check aliveRef before touching `this`.
            if (aliveRef->load(std::memory_order_acquire)) {
                inWindowWillClose = false;
            }
        }
    }
};

SettingsWindowMac::SettingsWindowMac(
    const AppSettings& currentSettings,
    std::string currentVersionLabelUtf8,
    std::optional<UpdateReleaseInfo> initialAvailableUpdate,
    std::function<void(std::function<void(UpdateCheckResultMac)>)> onCheckUpdateAsync,
    std::function<void(const UpdateReleaseInfo&,
                       std::function<void(int)>,
                       std::function<void(bool, std::string)>)> onInstallUpdateAsync,
    std::function<void(bool)> onHotkeyListeningChanged,
    std::function<void(const AppSettings&)> onSaved,
    std::function<void()> onClosed)
    : _impl(std::make_unique<Impl>(
          currentSettings,
          std::move(currentVersionLabelUtf8),
          std::move(initialAvailableUpdate),
          std::move(onCheckUpdateAsync),
          std::move(onInstallUpdateAsync),
          std::move(onHotkeyListeningChanged),
          std::move(onSaved),
          std::move(onClosed))) {}

SettingsWindowMac::~SettingsWindowMac() = default;

void SettingsWindowMac::Show() {
    if (_impl) {
        _impl->Show();
    }
}

void SettingsWindowMac::FocusIfOpen() {
    if (_impl) {
        _impl->FocusIfOpen();
    }
}

void SettingsWindowMac::SetAvailableUpdate(std::optional<UpdateReleaseInfo> release) {
    if (!_impl) {
        return;
    }
    auto aliveRef = _impl->alive;
    Impl* rawImpl = _impl.get();
    const std::optional<UpdateReleaseInfo> releaseCopy = std::move(release);
    if ([NSThread isMainThread]) {
        if (!aliveRef->load(std::memory_order_acquire)) {
            return;
        }
        rawImpl->ApplyAvailableUpdateOnMain(releaseCopy);
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!aliveRef->load(std::memory_order_acquire)) {
            return;
        }
        rawImpl->ApplyAvailableUpdateOnMain(releaseCopy);
    });
}

bool SettingsWindowMac::IsOpen() const noexcept {
    return _impl != nullptr && _impl->isOpen;
}

} // namespace swiftshot
