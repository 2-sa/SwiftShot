#include "macos/OverlayWindowMac.hpp"

#include "core/Annotations.hpp"
#include "core/Geometry.hpp"
#include "core/Imaging.hpp"
#include "core/ToolbarPositioner.hpp"
#include "macos/ImageExportMac.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cwctype>
#include <time.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace swiftshot {

class OverlayEventSink {
public:
    virtual ~OverlayEventSink() = default;
    virtual void DrawDisplay(size_t displayIndex, CGContextRef ctx, CGRect bounds) = 0;
    virtual void OnMouseDown(size_t displayIndex, NSPoint pt) = 0;
    virtual void OnMouseDragged(size_t displayIndex, NSPoint pt) = 0;
    virtual void OnMouseUp(size_t displayIndex, NSPoint pt) = 0;
    virtual void OnMouseMoved(size_t displayIndex, NSPoint pt) = 0;
    virtual void OnMouseExited(size_t displayIndex) = 0;
    virtual void OnRightMouseDown(size_t displayIndex, NSPoint pt) = 0;
    virtual void OnScrollWheel(size_t displayIndex, NSEvent* event) = 0;
    virtual void OnCursorUpdate(size_t displayIndex, NSPoint pt) = 0;
    virtual bool OnKeyEvent(NSEvent* event) = 0;
    virtual void OnInlineTextChanged(NSTextField* textField) = 0;
    virtual bool OnInlineTextCommand(NSTextView* textView, SEL commandSelector) = 0;
    virtual void OnWindowCloseRequested() = 0;
};

} // namespace swiftshot

@interface SwiftShotOverlayNSWindow : NSWindow
@property(nonatomic, assign) swiftshot::OverlayEventSink* sink;
@end

@implementation SwiftShotOverlayNSWindow

- (BOOL)canBecomeKeyWindow {
    return YES;
}

- (BOOL)canBecomeMainWindow {
    return YES;
}

- (BOOL)performKeyEquivalent:(NSEvent*)event {
    if (self.sink != nullptr && self.sink->OnKeyEvent(event)) {
        return YES;
    }
    return [super performKeyEquivalent:event];
}

@end

@interface SwiftShotOverlayWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) swiftshot::OverlayEventSink* sink;
@end

@implementation SwiftShotOverlayWindowDelegate

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.sink != nullptr) {
        self.sink->OnWindowCloseRequested();
    }
    return NO;
}

@end

@interface SwiftShotOverlayView : NSView <NSTextFieldDelegate>
@property(nonatomic, assign) swiftshot::OverlayEventSink* sink;
@property(nonatomic, assign) size_t displayIndex;
@property(nonatomic, strong) NSTrackingArea* trackingArea;
- (void)clearTrackingArea;
@end

@implementation SwiftShotOverlayView

- (BOOL)isFlipped {
    return YES;
}

- (BOOL)isOpaque {
    return YES;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    (void)event;
    return YES;
}

- (void)updateTrackingAreas {
    if (self.trackingArea != nil) {
        [self removeTrackingArea:self.trackingArea];
        self.trackingArea = nil;
    }
    const NSTrackingAreaOptions options =
        NSTrackingMouseMoved |
        NSTrackingMouseEnteredAndExited |
        NSTrackingCursorUpdate |
        NSTrackingActiveAlways |
        NSTrackingInVisibleRect;
    NSTrackingArea* area = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                        options:options
                                                          owner:self
                                                       userInfo:nil];
    [self addTrackingArea:area];
    self.trackingArea = area;
    [super updateTrackingAreas];
}

- (void)clearTrackingArea {
    if (self.trackingArea != nil) {
        [self removeTrackingArea:self.trackingArea];
        self.trackingArea = nil;
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSGraphicsContext* nsCtx = [NSGraphicsContext currentContext];
    if (nsCtx == nil || self.sink == nullptr) {
        return;
    }
    CGContextRef ctx = [nsCtx CGContext];
    if (ctx == nullptr) {
        return;
    }
    self.sink->DrawDisplay(self.displayIndex, ctx, self.bounds);
}

- (void)mouseDown:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    if (self.window != nil && !self.window.isKeyWindow) {
        [self.window makeKeyAndOrderFront:nil];
    }
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    self.sink->OnMouseDown(self.displayIndex, pt);
}

- (void)mouseDragged:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    self.sink->OnMouseDragged(self.displayIndex, pt);
}

- (void)mouseUp:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    self.sink->OnMouseUp(self.displayIndex, pt);
}

- (void)mouseMoved:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    self.sink->OnMouseMoved(self.displayIndex, pt);
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    if (self.sink != nullptr) {
        self.sink->OnMouseExited(self.displayIndex);
    }
}

- (void)rightMouseDown:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    self.sink->OnRightMouseDown(self.displayIndex, pt);
}

- (void)scrollWheel:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    self.sink->OnScrollWheel(self.displayIndex, event);
}

- (void)cursorUpdate:(NSEvent*)event {
    if (self.sink == nullptr) {
        return;
    }
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    self.sink->OnCursorUpdate(self.displayIndex, pt);
}

- (void)keyDown:(NSEvent*)event {
    if (self.sink != nullptr && self.sink->OnKeyEvent(event)) {
        return;
    }
    [super keyDown:event];
}

- (void)controlTextDidChange:(NSNotification*)obj {
    if (self.sink == nullptr) {
        return;
    }
    if ([obj.object isKindOfClass:[NSTextField class]]) {
        NSTextField* field = obj.object;
        self.sink->OnInlineTextChanged(field);
    }
}

- (BOOL)control:(NSControl*)control textView:(NSTextView*)textView doCommandBySelector:(SEL)commandSelector {
    (void)control;
    if (self.sink == nullptr) {
        return NO;
    }
    return self.sink->OnInlineTextCommand(textView, commandSelector) ? YES : NO;
}

@end

namespace swiftshot {

namespace {

// Toolbar geometry (logical points).
constexpr int kBtnSize = 32;
constexpr int kVertBarW = 38;
constexpr int kVertBarH = 302;
constexpr int kVertPadX = 3;
constexpr int kVertPadTop = 6;
constexpr int kVertToolGap = 4;
constexpr int kVertSepGap = 10;
constexpr int kVertButtonCount = 8; // 0..6 tools, 7 color swatch

constexpr int kHorizBarW = 206;
constexpr int kHorizBarH = 38;
constexpr int kHorizPad = 3;
constexpr int kHorizSepGap = 8;
constexpr int kHorizButtonCount = 6; // 0 Undo, 1 Redo, 2 FullScreen, 3 Copy, 4 Save, 5 Cancel

// HSV Color Picker Popover geometry (logical points).
constexpr int kPickerW = 186;
constexpr int kPickerH = 190;
constexpr int kSvX = 10;
constexpr int kSvY = 10;
constexpr int kSvW = 140;
constexpr int kSvH = 120;
constexpr int kHueX = 158;
constexpr int kHueY = 10;
constexpr int kHueW = 18;
constexpr int kHueH = 120;
constexpr int kPresetStartX = 10;
constexpr int kPresetStartY = 138;
constexpr int kPresetSize = 18;
constexpr int kPresetGap = 3;
constexpr int kPreviewX = 10;
constexpr int kPreviewY = 162;
constexpr int kPreviewSize = 20;
constexpr int kHexX = 38;
constexpr int kHexY = 162;
constexpr int kHexW = 138;
constexpr int kHexH = 20;

// Selection handles & stroke limits.
constexpr CGFloat kHandleSize = 6.0;
constexpr int kCornerOutGrab = 14;
constexpr int kEdgeOutGrab = 10;
constexpr int kMaxInwardGrab = 8;
constexpr int kMinSelectionSide = 4;
constexpr int kReselectThresholdPt = 4;
constexpr size_t kMaxStrokePoints = 8192u;
constexpr float kStrokeDecimationDistSq = 2.25f; // 1.5 pt squared

constexpr float kDefaultStrokeWidth = 3.0f;
constexpr float kDefaultHighlighterWidth = 16.0f;
constexpr float kDefaultTextFontSize = 18.0f;
constexpr int kDefaultPixelBlockSize = 10;

// Standard macOS ANSI virtual key codes (layout-independent for Arabic + English keyboards).
constexpr unsigned short kKeyCodeA = 0x00u;
constexpr unsigned short kKeyCodeS = 0x01u;
constexpr unsigned short kKeyCodeZ = 0x06u;
constexpr unsigned short kKeyCodeX = 0x07u;
constexpr unsigned short kKeyCodeC = 0x08u;
constexpr unsigned short kKeyCodeV = 0x09u;
constexpr unsigned short kKeyCodeY = 0x10u;
constexpr unsigned short kKeyCodeReturn = 0x24u;
constexpr unsigned short kKeyCodeEscape = 0x35u;
constexpr unsigned short kKeyCodeKeypadEnter = 0x4Cu;

constexpr std::array<ColorRgba, 8> kQuickPresets = {{
    ColorRgba{0xFF, 0x2D, 0x2D, 0xFF}, // #FF2D2D
    ColorRgba{0xFF, 0x95, 0x00, 0xFF}, // #FF9500
    ColorRgba{0xFF, 0xCC, 0x00, 0xFF}, // #FFCC00
    ColorRgba{0x57, 0xF2, 0x87, 0xFF}, // #57F287
    ColorRgba{0x00, 0xB0, 0xF4, 0xFF}, // #00B0F4
    ColorRgba{0x58, 0x65, 0xF2, 0xFF}, // #5865F2
    ColorRgba{0xFF, 0xFF, 0xFF, 0xFF}, // #FFFFFF
    ColorRgba{0x11, 0x11, 0x11, 0xFF}, // #111111
}};

struct ScopedCGImage {
    CGImageRef ref = nullptr;

    explicit ScopedCGImage(CGImageRef image = nullptr) noexcept : ref(image) {}
    ~ScopedCGImage() { reset(); }

    ScopedCGImage(const ScopedCGImage&) = delete;
    ScopedCGImage& operator=(const ScopedCGImage&) = delete;

    void reset(CGImageRef next = nullptr) noexcept {
        if (ref != nullptr) {
            CGImageRelease(ref);
        }
        ref = next;
    }

    explicit operator bool() const noexcept { return ref != nullptr; }
};

void SetFillHex(CGContextRef ctx, uint32_t rgb, CGFloat alpha = 1.0) noexcept {
    CGContextSetRGBFillColor(
        ctx,
        static_cast<CGFloat>((rgb >> 16) & 0xFFu) / 255.0,
        static_cast<CGFloat>((rgb >> 8) & 0xFFu) / 255.0,
        static_cast<CGFloat>(rgb & 0xFFu) / 255.0,
        alpha);
}

void SetStrokeHex(CGContextRef ctx, uint32_t rgb, CGFloat alpha = 1.0) noexcept {
    CGContextSetRGBStrokeColor(
        ctx,
        static_cast<CGFloat>((rgb >> 16) & 0xFFu) / 255.0,
        static_cast<CGFloat>((rgb >> 8) & 0xFFu) / 255.0,
        static_cast<CGFloat>(rgb & 0xFFu) / 255.0,
        alpha);
}

void SetFillRgba(CGContextRef ctx, const ColorRgba& c, CGFloat alphaScale = 1.0) noexcept {
    CGContextSetRGBFillColor(
        ctx,
        static_cast<CGFloat>(c.r) / 255.0,
        static_cast<CGFloat>(c.g) / 255.0,
        static_cast<CGFloat>(c.b) / 255.0,
        (static_cast<CGFloat>(c.a) / 255.0) * alphaScale);
}

CGRect ToCGRect(const IntRect& r) noexcept {
    return CGRectMake(
        static_cast<CGFloat>(r.x),
        static_cast<CGFloat>(r.y),
        static_cast<CGFloat>(r.width),
        static_cast<CGFloat>(r.height));
}

void FillRoundedRect(CGContextRef ctx, CGRect rect, CGFloat radius, uint32_t rgb, CGFloat alpha = 1.0) noexcept {
    if (rect.size.width <= 0.0 || rect.size.height <= 0.0) {
        return;
    }
    const CGFloat r = std::min({std::max<CGFloat>(0.0, radius), rect.size.width * 0.5, rect.size.height * 0.5});
    CGPathRef path = CGPathCreateWithRoundedRect(rect, r, r, nullptr);
    if (path != nullptr) {
        SetFillHex(ctx, rgb, alpha);
        CGContextAddPath(ctx, path);
        CGContextFillPath(ctx);
        CGPathRelease(path);
    }
}

void FillRoundedRectRgba(CGContextRef ctx, CGRect rect, CGFloat radius, const ColorRgba& c, CGFloat alphaScale = 1.0) noexcept {
    if (rect.size.width <= 0.0 || rect.size.height <= 0.0) {
        return;
    }
    const CGFloat r = std::min({std::max<CGFloat>(0.0, radius), rect.size.width * 0.5, rect.size.height * 0.5});
    CGPathRef path = CGPathCreateWithRoundedRect(rect, r, r, nullptr);
    if (path != nullptr) {
        SetFillRgba(ctx, c, alphaScale);
        CGContextAddPath(ctx, path);
        CGContextFillPath(ctx);
        CGPathRelease(path);
    }
}

void StrokeRoundedRect(CGContextRef ctx, CGRect rect, CGFloat radius, uint32_t rgb, CGFloat lineWidth, CGFloat alpha = 1.0) noexcept {
    if (rect.size.width <= 0.0 || rect.size.height <= 0.0) {
        return;
    }
    const CGFloat r = std::min({std::max<CGFloat>(0.0, radius), rect.size.width * 0.5, rect.size.height * 0.5});
    CGPathRef path = CGPathCreateWithRoundedRect(rect, r, r, nullptr);
    if (path != nullptr) {
        SetStrokeHex(ctx, rgb, alpha);
        CGContextSetLineWidth(ctx, lineWidth);
        CGContextAddPath(ctx, path);
        CGContextStrokePath(ctx);
        CGPathRelease(path);
    }
}

// Draws a top-down CGImageRef right-side-up inside a flipped (top-left, Y-down) CGContextRef.
void DrawCGImageFlipped(CGContextRef ctx, CGRect rect, CGImageRef image) noexcept {
    if (ctx == nullptr || image == nullptr || rect.size.width <= 0.0 || rect.size.height <= 0.0) {
        return;
    }
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, rect.origin.x, rect.origin.y + rect.size.height);
    CGContextScaleCTM(ctx, 1.0, -1.0);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, rect.size.width, rect.size.height), image);
    CGContextRestoreGState(ctx);
}

double DisplayBackingScale(const CapturedDisplayMac& d) noexcept {
    return (d.backingScale >= 1.0) ? d.backingScale : 1.0;
}

int DisplayLogicalWidth(const CapturedDisplayMac& d) noexcept {
    if (d.cgBoundsPoints.width > 0) {
        return d.cgBoundsPoints.width;
    }
    if (d.appKitFrameW >= 1.0) {
        return std::max(1, static_cast<int>(std::lround(d.appKitFrameW)));
    }
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(d.pixels.width) / DisplayBackingScale(d))));
}

int DisplayLogicalHeight(const CapturedDisplayMac& d) noexcept {
    if (d.cgBoundsPoints.height > 0) {
        return d.cgBoundsPoints.height;
    }
    if (d.appKitFrameH >= 1.0) {
        return std::max(1, static_cast<int>(std::lround(d.appKitFrameH)));
    }
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(d.pixels.height) / DisplayBackingScale(d))));
}

IntRect DisplayLocalBounds(const CapturedDisplayMac& d) noexcept {
    return IntRect{0, 0, DisplayLogicalWidth(d), DisplayLogicalHeight(d)};
}

IntRect LogicalRectToPixelRect(const IntRect& logical, const CapturedDisplayMac& d) noexcept {
    const double scale = DisplayBackingScale(d);
    const int pxX = static_cast<int>(std::lround(static_cast<double>(logical.x) * scale));
    const int pxY = static_cast<int>(std::lround(static_cast<double>(logical.y) * scale));
    const int pxR = static_cast<int>(std::lround(static_cast<double>(logical.right()) * scale));
    const int pxB = static_cast<int>(std::lround(static_cast<double>(logical.bottom()) * scale));
    return IntRect::FromPoints(pxX, pxY, pxR, pxB)
        .Intersect(IntRect{0, 0, d.pixels.width, d.pixels.height});
}

int PixelBlockSizeForDisplay(int logicalBlockSize, const CapturedDisplayMac& d) noexcept {
    const double scale = DisplayBackingScale(d);
    return std::max(4, static_cast<int>(std::lround(static_cast<double>(logicalBlockSize) * scale)));
}

int VerticalButtonTop(int index) noexcept {
    int y = kVertPadTop + index * (kBtnSize + kVertToolGap);
    if (index == 7) {
        y = kVertPadTop + 7 * kBtnSize + 6 * kVertToolGap + kVertSepGap;
    }
    return y;
}

int HorizontalButtonLeft(int index) noexcept {
    int x = kHorizPad + index * kBtnSize;
    if (index == 5) {
        x += kHorizSepGap;
    }
    return x;
}

NSString* Utf8ToNSString(std::string_view utf8) {
    if (utf8.empty()) {
        return @"";
    }
    NSString* str = [[NSString alloc] initWithBytes:utf8.data()
                                             length:utf8.size()
                                           encoding:NSUTF8StringEncoding];
    return (str != nil) ? str : @"";
}

std::wstring NSStringToWide(NSString* str) {
    if (str == nil || str.length == 0u) {
        return {};
    }
    const char* utf8 = [str UTF8String];
    if (utf8 == nullptr) {
        return {};
    }
    return Utf8ToWide(std::string_view(utf8));
}

std::string BuildDefaultFileNameUtf8(ImageFormat format) {
    const std::time_t now = std::time(nullptr);
    struct tm localTm{};
    ::localtime_r(&now, &localTm);
    const char* ext = (format == ImageFormat::Jpg) ? "jpg" : "png";
    char buf[64]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "SwiftShot_%04d%02d%02d_%02d%02d%02d.%s",
        localTm.tm_year + 1900,
        localTm.tm_mon + 1,
        localTm.tm_mday,
        localTm.tm_hour,
        localTm.tm_min,
        localTm.tm_sec,
        ext);
    return std::string(buf);
}

bool IsDarkInk(const ColorRgba& c) noexcept {
    const double luma =
        0.299 * static_cast<double>(c.r) +
        0.587 * static_cast<double>(c.g) +
        0.114 * static_cast<double>(c.b);
    return luma < 46.0;
}

void DrawToolGlyphCG(CGContextRef ctx, int index, CGRect btn, bool active) noexcept {
    const CGFloat cx = CGRectGetMidX(btn);
    const CGFloat cy = CGRectGetMidY(btn);
    CGContextSaveGState(ctx);
    SetStrokeHex(ctx, active ? 0xFFFFFFu : 0xF2F3F5u);
    SetFillHex(ctx, active ? 0xFFFFFFu : 0xF2F3F5u);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);

    switch (index) {
        case 0: { // Pen (angled pencil outline + ferrule)
            CGContextSetLineWidth(ctx, 1.5);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 6.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx - 4.5, cy + 2.2);
            CGContextAddLineToPoint(ctx, cx + 3.0, cy - 5.3);
            CGContextAddLineToPoint(ctx, cx + 5.3, cy - 3.0);
            CGContextAddLineToPoint(ctx, cx - 2.2, cy + 4.5);
            CGContextClosePath(ctx);
            CGContextStrokePath(ctx);

            CGContextSetLineWidth(ctx, 1.2);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx + 1.3, cy - 3.6);
            CGContextAddLineToPoint(ctx, cx + 3.6, cy - 1.3);
            CGContextStrokePath(ctx);
            break;
        }
        case 1: { // Line
            CGContextSetLineWidth(ctx, 1.8);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 6.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 6.0);
            CGContextStrokePath(ctx);
            break;
        }
        case 2: { // Arrow
            CGContextSetLineWidth(ctx, 1.8);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 6.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 6.0);
            CGContextStrokePath(ctx);

            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx + 1.0, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 1.0);
            CGContextStrokePath(ctx);
            break;
        }
        case 3: { // Rectangle
            CGContextSetLineWidth(ctx, 1.7);
            CGContextSetLineJoin(ctx, kCGLineJoinMiter);
            CGContextStrokeRect(ctx, CGRectMake(cx - 6.0, cy - 5.0, 12.0, 10.0));
            break;
        }
        case 4: { // Highlighter (chisel-tip marker + baseline)
            CGContextSetLineWidth(ctx, 1.4);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 3.5, cy + 2.5);
            CGContextAddLineToPoint(ctx, cx + 2.5, cy - 5.5);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 2.0);
            CGContextAddLineToPoint(ctx, cx, cy + 6.0);
            CGContextClosePath(ctx);
            CGContextStrokePath(ctx);

            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 3.5, cy + 2.5);
            CGContextAddLineToPoint(ctx, cx - 6.0, cy + 5.5);
            CGContextAddLineToPoint(ctx, cx - 3.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx, cy + 6.0);
            CGContextClosePath(ctx);
            CGContextStrokePath(ctx);

            CGContextSetLineWidth(ctx, 1.3);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 6.5, cy + 7.2);
            CGContextAddLineToPoint(ctx, cx + 3.5, cy + 7.2);
            CGContextStrokePath(ctx);
            break;
        }
        case 5: { // Text ('T')
            CGContextSetLineWidth(ctx, 1.8);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 5.5, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx + 5.5, cy - 6.0);
            CGContextMoveToPoint(ctx, cx, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx, cy + 6.0);
            CGContextStrokePath(ctx);

            CGContextSetLineWidth(ctx, 1.4);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 3.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx + 3.0, cy + 6.0);
            CGContextStrokePath(ctx);
            break;
        }
        case 6: { // Pixelate (3x3 checkerboard mosaic)
            constexpr CGFloat cell = 4.0;
            const CGFloat startX = cx - 6.0;
            const CGFloat startY = cy - 6.0;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    if (((r + c) % 2) == 0) {
                        CGContextFillRect(
                            ctx,
                            CGRectMake(startX + c * cell, startY + r * cell, cell, cell));
                    }
                }
            }
            break;
        }
        default:
            break;
    }

    CGContextRestoreGState(ctx);
}

void DrawActionGlyphCG(CGContextRef ctx, int index, CGRect btn, bool enabled, bool activeAccent, bool hoveredDanger) noexcept {
    const CGFloat cx = CGRectGetMidX(btn);
    const CGFloat cy = CGRectGetMidY(btn);
    CGContextSaveGState(ctx);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);

    uint32_t colorHex = 0xF2F3F5u;
    CGFloat alpha = 1.0;
    if (index == 5) {
        colorHex = hoveredDanger ? 0xFFFFFFu : 0xF23F43u;
    } else if (!enabled) {
        colorHex = 0x949BA4u;
        alpha = 0.45;
    } else if (activeAccent) {
        colorHex = 0xFFFFFFu;
    }

    SetStrokeHex(ctx, colorHex, alpha);
    SetFillHex(ctx, colorHex, alpha);

    switch (index) {
        case 0: { // Undo (curved arrow left)
            CGContextSetLineWidth(ctx, 1.6);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 5.5, cy - 2.0);
            CGContextAddLineToPoint(ctx, cx + 1.5, cy - 2.0);
            CGContextAddArcToPoint(ctx, cx + 5.5, cy - 2.0, cx + 5.5, cy + 1.8, 3.5);
            CGContextAddArcToPoint(ctx, cx + 5.5, cy + 5.5, cx + 1.5, cy + 5.5, 3.5);
            CGContextAddLineToPoint(ctx, cx - 2.0, cy + 5.5);
            CGContextStrokePath(ctx);

            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 2.2, cy - 5.5);
            CGContextAddLineToPoint(ctx, cx - 5.8, cy - 2.0);
            CGContextAddLineToPoint(ctx, cx - 2.2, cy + 1.5);
            CGContextStrokePath(ctx);
            break;
        }
        case 1: { // Redo (curved arrow right)
            CGContextSetLineWidth(ctx, 1.6);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx + 5.5, cy - 2.0);
            CGContextAddLineToPoint(ctx, cx - 1.5, cy - 2.0);
            CGContextAddArcToPoint(ctx, cx - 5.5, cy - 2.0, cx - 5.5, cy + 1.8, 3.5);
            CGContextAddArcToPoint(ctx, cx - 5.5, cy + 5.5, cx - 1.5, cy + 5.5, 3.5);
            CGContextAddLineToPoint(ctx, cx + 2.0, cy + 5.5);
            CGContextStrokePath(ctx);

            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx + 2.2, cy - 5.5);
            CGContextAddLineToPoint(ctx, cx + 5.8, cy - 2.0);
            CGContextAddLineToPoint(ctx, cx + 2.2, cy + 1.5);
            CGContextStrokePath(ctx);
            break;
        }
        case 2: { // Full-Screen (4 corner brackets)
            CGContextSetLineWidth(ctx, 1.7);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 6.0, cy - 2.0);
            CGContextAddLineToPoint(ctx, cx - 6.0, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx - 2.0, cy - 6.0);

            CGContextMoveToPoint(ctx, cx + 2.0, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy - 2.0);

            CGContextMoveToPoint(ctx, cx - 6.0, cy + 2.0);
            CGContextAddLineToPoint(ctx, cx - 6.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx - 2.0, cy + 6.0);

            CGContextMoveToPoint(ctx, cx + 2.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy + 6.0);
            CGContextAddLineToPoint(ctx, cx + 6.0, cy + 2.0);
            CGContextStrokePath(ctx);
            break;
        }
        case 3: { // Copy (overlapping sheets)
            CGContextSetLineWidth(ctx, 1.5);
            CGContextSetLineJoin(ctx, kCGLineJoinMiter);
            CGContextStrokeRect(ctx, CGRectMake(cx - 5.5, cy - 2.5, 8.0, 8.5));
            CGContextStrokeRect(ctx, CGRectMake(cx - 2.5, cy - 6.0, 8.0, 8.5));
            break;
        }
        case 4: { // Save (floppy disk glyph)
            CGContextSetLineWidth(ctx, 1.5);
            CGContextSetLineJoin(ctx, kCGLineJoinMiter);
            CGContextStrokeRect(ctx, CGRectMake(cx - 6.0, cy - 6.0, 12.0, 12.0));
            CGContextStrokeRect(ctx, CGRectMake(cx - 3.0, cy - 6.0, 6.0, 4.0));
            CGContextStrokeRect(ctx, CGRectMake(cx - 3.0, cy + 1.0, 6.0, 5.0));
            break;
        }
        case 5: { // Cancel (X)
            CGContextSetLineWidth(ctx, 1.8);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, cx - 5.0, cy - 5.0);
            CGContextAddLineToPoint(ctx, cx + 5.0, cy + 5.0);
            CGContextMoveToPoint(ctx, cx + 5.0, cy - 5.0);
            CGContextAddLineToPoint(ctx, cx - 5.0, cy + 5.0);
            CGContextStrokePath(ctx);
            break;
        }
        default:
            break;
    }

    CGContextRestoreGState(ctx);
}

struct DisplaySlot {
    CapturedDisplayMac display;
    PixelBuffer workingBuffer;
    CGImageRef cachedImage = nullptr;
    UndoRedoStack undoStack;

    SwiftShotOverlayNSWindow* window = nil;
    SwiftShotOverlayView* view = nil;
    SwiftShotOverlayWindowDelegate* windowDelegate = nil;
};

} // namespace

struct OverlaySessionMac::Impl final : public OverlayEventSink {
    std::vector<DisplaySlot> slots;
    AppSettings settings;
    bool initialFullScreen = false;
    std::function<void(const std::string& colorHex)> onColorChanged;
    std::function<void(const std::string& titleUtf8, const std::string& bodyUtf8)> onNotify;
    std::function<void()> onClosed;

    bool isOpen = false;
    bool hasSelection = false;
    bool allDisplaysMode = false;
    size_t activeDisplayIndex = 0u;
    IntRect selection{};
    IntRect dragInitialSelection{};

    bool isSelecting = false;
    bool pendingReselect = false;
    size_t pendingReselectDisplay = 0u;
    bool isMovingSelection = false;
    int activeResizeHandle = -1;
    bool isDrawing = false;
    size_t drawingDisplayIndex = 0u;
    PointF dragStart{};

    std::optional<ToolKind> activeTool;
    ColorRgba activeColor{};
    float strokeWidth = kDefaultStrokeWidth;
    float highlighterWidth = kDefaultHighlighterWidth;
    float textFontSize = kDefaultTextFontSize;
    int pixelBlockSize = kDefaultPixelBlockSize;

    float pickerHue = 0.0f;
    float pickerSat = 1.0f;
    float pickerVal = 1.0f;
    bool colorPopoverOpen = false;
    bool draggingSv = false;
    bool draggingHue = false;
    CGImageRef svImage = nullptr;
    CGImageRef hueImage = nullptr;
    float svImageHue = -1.0f;

    IntRect verticalBarRect{};
    IntRect horizontalBarRect{};
    IntRect colorPopoverRect{};
    int hoverVIndex = -1;
    int hoverHIndex = -1;
    int hoverPresetIndex = -1;

    std::vector<size_t> undoDisplayHistory;
    std::vector<size_t> redoDisplayHistory;
    std::optional<AnnotationItem> activeItem;

    NSTextField* textField = nil;
    size_t textFieldDisplayIndex = 0u;
    CGFloat textFieldAnchorX = 0.0;
    CGFloat textFieldClipL = 0.0;
    CGFloat textFieldClipR = 0.0;

    bool modalDialogOpen = false;
    bool closing = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    Impl(
        std::vector<CapturedDisplayMac> displaysIn,
        AppSettings settingsIn,
        bool initialFullScreenIn,
        std::function<void(const std::string&)> onColorChangedIn,
        std::function<void(const std::string&, const std::string&)> onNotifyIn,
        std::function<void()> onClosedIn)
        : settings(std::move(settingsIn))
        , initialFullScreen(initialFullScreenIn)
        , onColorChanged(std::move(onColorChangedIn))
        , onNotify(std::move(onNotifyIn))
        , onClosed(std::move(onClosedIn))
        , activeColor(ColorRgba::FromHex(settings.defaultColorHex)) {
        const ColorHsv hsv = activeColor.ToHsv();
        pickerHue = hsv.h;
        pickerSat = hsv.s;
        pickerVal = hsv.v;
        slots.reserve(displaysIn.size());
        for (auto& disp : displaysIn) {
            DisplaySlot slot{};
            slot.display = std::move(disp);
            slots.push_back(std::move(slot));
        }
    }

    ~Impl() override {
        if (alive) {
            *alive = false;
        }
        onClosed = nullptr;
        if (modalDialogOpen) {
            [NSApp abortModal];
            modalDialogOpen = false;
        }
        ReleaseAndCloseAllWindows();
        ReleaseHeavyResources();
    }

    const PixelBuffer& ActiveBuffer(const DisplaySlot& slot) const noexcept {
        return slot.workingBuffer.empty() ? slot.display.pixels : slot.workingBuffer;
    }

    bool EnsureWorkingBuffer(DisplaySlot& slot) {
        if (!slot.workingBuffer.empty()) {
            return true;
        }
        slot.workingBuffer = slot.display.pixels.DeepCopy();
        return !slot.workingBuffer.empty();
    }

    bool RebuildDisplayImage(DisplaySlot& slot) {
        if (slot.cachedImage != nullptr) {
            CGImageRelease(slot.cachedImage);
            slot.cachedImage = nullptr;
        }
        const PixelBuffer& buf = ActiveBuffer(slot);
        if (buf.empty()) {
            return false;
        }
        slot.cachedImage = ImageExportMac::CreateCGImageFromPixelBuffer(buf);
        return slot.cachedImage != nullptr;
    }

    void EnsureColorPickerImages() {
        if (hueImage == nullptr) {
            PixelBuffer hueBuf = PixelBuffer::Create(1, kHueH);
            if (!hueBuf.empty()) {
                for (int y = 0; y < kHueH; ++y) {
                    const float h = (static_cast<float>(y) / static_cast<float>(kHueH - 1)) * 359.99f;
                    const ColorRgba c = ColorRgba::FromHsv(h, 1.0f, 1.0f);
                    const size_t off = static_cast<size_t>(y) * static_cast<size_t>(hueBuf.stride);
                    hueBuf.pixels[off + 0u] = c.b;
                    hueBuf.pixels[off + 1u] = c.g;
                    hueBuf.pixels[off + 2u] = c.r;
                    hueBuf.pixels[off + 3u] = 0xFFu;
                }
                hueImage = ImageExportMac::CreateCGImageFromPixelBuffer(hueBuf);
            }
        }

        if (svImage == nullptr || std::fabs(svImageHue - pickerHue) > 0.01f) {
            constexpr int kSvTexSize = 64;
            PixelBuffer svBuf = PixelBuffer::Create(kSvTexSize, kSvTexSize);
            if (!svBuf.empty()) {
                for (int y = 0; y < kSvTexSize; ++y) {
                    const float v = 1.0f - (static_cast<float>(y) / static_cast<float>(kSvTexSize - 1));
                    uint8_t* row = svBuf.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(svBuf.stride);
                    for (int x = 0; x < kSvTexSize; ++x) {
                        const float s = static_cast<float>(x) / static_cast<float>(kSvTexSize - 1);
                        const ColorRgba c = ColorRgba::FromHsv(pickerHue, s, v);
                        const size_t off = static_cast<size_t>(x) * 4u;
                        row[off + 0u] = c.b;
                        row[off + 1u] = c.g;
                        row[off + 2u] = c.r;
                        row[off + 3u] = 0xFFu;
                    }
                }
                CGImageRef nextSv = ImageExportMac::CreateCGImageFromPixelBuffer(svBuf);
                if (nextSv != nullptr) {
                    if (svImage != nullptr) {
                        CGImageRelease(svImage);
                    }
                    svImage = nextSv;
                    svImageHue = pickerHue;
                }
            }
        }
    }

    void ReleaseHeavyResources() {
        if (svImage != nullptr) {
            CGImageRelease(svImage);
            svImage = nullptr;
        }
        if (hueImage != nullptr) {
            CGImageRelease(hueImage);
            hueImage = nullptr;
        }
        svImageHue = -1.0f;

        for (auto& slot : slots) {
            if (slot.cachedImage != nullptr) {
                CGImageRelease(slot.cachedImage);
                slot.cachedImage = nullptr;
            }
            slot.workingBuffer.Clear();
            slot.display.pixels.Clear();
            slot.undoStack.Clear();
        }
        undoDisplayHistory.clear();
        redoDisplayHistory.clear();
        activeItem.reset();
    }

    void ReleaseAndCloseAllWindows() {
        RemoveInlineTextField(false);
        for (auto& slot : slots) {
            if (slot.view != nil) {
                slot.view.sink = nullptr;
                [slot.view clearTrackingArea];
            }
            if (slot.windowDelegate != nil) {
                slot.windowDelegate.sink = nullptr;
            }
            if (slot.window != nil) {
                slot.window.sink = nullptr;
                slot.window.delegate = nil;
                [slot.window orderOut:nil];
                [slot.window close];
                slot.window = nil;
            }
            slot.view = nil;
            slot.windowDelegate = nil;
        }
        isOpen = false;
    }

    void InvalidateDisplay(size_t displayIndex) {
        if (displayIndex < slots.size() && slots[displayIndex].view != nil) {
            [slots[displayIndex].view setNeedsDisplay:YES];
        }
    }

    void InvalidateAllDisplays() {
        for (auto& slot : slots) {
            if (slot.view != nil) {
                [slot.view setNeedsDisplay:YES];
            }
        }
    }

    IntRect ActiveClipBoundsForDisplay(size_t displayIndex) const noexcept {
        if (displayIndex >= slots.size()) {
            return IntRect{};
        }
        if (allDisplaysMode) {
            return DisplayLocalBounds(slots[displayIndex].display);
        }
        if (hasSelection && displayIndex == activeDisplayIndex) {
            return selection;
        }
        return IntRect{};
    }

    void UpdateToolbarRects() {
        if (slots.empty() || activeDisplayIndex >= slots.size() || (!hasSelection && !allDisplaysMode)) {
            verticalBarRect = IntRect{};
            horizontalBarRect = IntRect{};
            colorPopoverRect = IntRect{};
            return;
        }

        const IntRect monitorBounds = DisplayLocalBounds(slots[activeDisplayIndex].display);
        const IntRect anchorSelection = allDisplaysMode ? monitorBounds : selection;
        if (anchorSelection.empty()) {
            verticalBarRect = IntRect{};
            horizontalBarRect = IntRect{};
            colorPopoverRect = IntRect{};
            return;
        }

        const ToolbarLayout layout = ToolbarPositioner::Compute(
            anchorSelection, monitorBounds, kHorizBarW, kHorizBarH, kVertBarW, kVertBarH);
        horizontalBarRect = layout.horizontalRect;
        verticalBarRect = layout.verticalRect;

        constexpr int kGap = 6;
        int px = verticalBarRect.x - kPickerW - kGap;
        if (px < monitorBounds.x + kGap) {
            px = verticalBarRect.right() + kGap;
        }
        px = std::clamp(
            px,
            monitorBounds.x + kGap,
            std::max(monitorBounds.x + kGap, monitorBounds.right() - kPickerW - kGap));
        int py = verticalBarRect.y + VerticalButtonTop(7) - (kPickerH - kBtnSize);
        py = std::clamp(
            py,
            monitorBounds.y + kGap,
            std::max(monitorBounds.y + kGap, monitorBounds.bottom() - kPickerH - kGap));
        colorPopoverRect = IntRect{px, py, kPickerW, kPickerH};
    }

    void ClearAllAnnotationsAndWorkingBuffers() {
        for (size_t i = 0u; i < slots.size(); ++i) {
            slots[i].undoStack.Clear();
            if (!slots[i].workingBuffer.empty()) {
                slots[i].workingBuffer.Clear();
                (void)RebuildDisplayImage(slots[i]);
            }
        }
        undoDisplayHistory.clear();
        redoDisplayHistory.clear();
        activeItem.reset();
    }

    void ComputeAllDisplaysPixelSize(int& outW, int& outH) const noexcept {
        bool anyValid = false;
        int64_t minX = 0;
        int64_t minY = 0;
        int64_t maxR = 0;
        int64_t maxB = 0;
        double maxScale = 1.0;

        for (const auto& slot : slots) {
            const CapturedDisplayMac& d = slot.display;
            if (d.pixels.empty()) {
                continue;
            }
            const int64_t x = static_cast<int64_t>(d.cgBoundsPoints.x);
            const int64_t y = static_cast<int64_t>(d.cgBoundsPoints.y);
            const int64_t r = x + static_cast<int64_t>(DisplayLogicalWidth(d));
            const int64_t b = y + static_cast<int64_t>(DisplayLogicalHeight(d));
            if (!anyValid) {
                minX = x;
                minY = y;
                maxR = r;
                maxB = b;
                anyValid = true;
            } else {
                minX = std::min(minX, x);
                minY = std::min(minY, y);
                maxR = std::max(maxR, r);
                maxB = std::max(maxB, b);
            }
            maxScale = std::max(maxScale, DisplayBackingScale(d));
        }

        if (!anyValid) {
            outW = 0;
            outH = 0;
            return;
        }
        outW = std::max(0, static_cast<int>(std::lround(static_cast<double>(maxR - minX) * maxScale)));
        outH = std::max(0, static_cast<int>(std::lround(static_cast<double>(maxB - minY) * maxScale)));
    }

    void ApplyColorChange(const ColorRgba& nextColor, bool syncHsv) {
        activeColor = nextColor;
        if (syncHsv) {
            const ColorHsv hsv = activeColor.ToHsv();
            pickerHue = hsv.h;
            pickerSat = hsv.s;
            pickerVal = hsv.v;
        }
        const std::string newHex = activeColor.ToHex();
        if (newHex != settings.defaultColorHex) {
            settings.defaultColorHex = newHex;
            if (onColorChanged) {
                onColorChanged(newHex);
            }
        }
        InvalidateDisplay(activeDisplayIndex);
    }

    void UpdateColorFromSvPoint(NSPoint pt) {
        const float lx = static_cast<float>(pt.x) - static_cast<float>(colorPopoverRect.x);
        const float ly = static_cast<float>(pt.y) - static_cast<float>(colorPopoverRect.y);
        pickerSat = std::clamp((lx - static_cast<float>(kSvX)) / static_cast<float>(kSvW), 0.0f, 1.0f);
        pickerVal = 1.0f - std::clamp((ly - static_cast<float>(kSvY)) / static_cast<float>(kSvH), 0.0f, 1.0f);
        ApplyColorChange(ColorRgba::FromHsv(pickerHue, pickerSat, pickerVal), false);
    }

    void UpdateColorFromHuePoint(NSPoint pt) {
        const float ly = static_cast<float>(pt.y) - static_cast<float>(colorPopoverRect.y);
        const float t = std::clamp((ly - static_cast<float>(kHueY)) / static_cast<float>(kHueH), 0.0f, 1.0f);
        pickerHue = t * 359.99f;
        ApplyColorChange(ColorRgba::FromHsv(pickerHue, pickerSat, pickerVal), false);
    }

    bool Show() {
        if (isOpen) {
            return true;
        }
        if (slots.empty()) {
            return false;
        }
        for (const auto& slot : slots) {
            if (slot.display.pixels.empty()) {
                return false;
            }
        }

        @autoreleasepool {
            for (auto& slot : slots) {
                if (!RebuildDisplayImage(slot)) {
                    ReleaseAndCloseAllWindows();
                    ReleaseHeavyResources();
                    return false;
                }
            }

            const NSPoint mouseLoc = [NSEvent mouseLocation];
            size_t keyIndex = 0u;
            bool foundMouseDisplay = false;

            for (size_t i = 0u; i < slots.size(); ++i) {
                DisplaySlot& slot = slots[i];
                const CapturedDisplayMac& d = slot.display;
                const CGFloat frameW = (d.appKitFrameW >= 1.0)
                    ? static_cast<CGFloat>(d.appKitFrameW)
                    : static_cast<CGFloat>(DisplayLogicalWidth(d));
                const CGFloat frameH = (d.appKitFrameH >= 1.0)
                    ? static_cast<CGFloat>(d.appKitFrameH)
                    : static_cast<CGFloat>(DisplayLogicalHeight(d));
                const NSRect winFrame = NSMakeRect(
                    static_cast<CGFloat>(d.appKitFrameX),
                    static_cast<CGFloat>(d.appKitFrameY),
                    frameW,
                    frameH);

                SwiftShotOverlayNSWindow* win = [[SwiftShotOverlayNSWindow alloc]
                    initWithContentRect:winFrame
                              styleMask:NSWindowStyleMaskBorderless
                                backing:NSBackingStoreBuffered
                                  defer:NO];
                if (win == nil) {
                    ReleaseAndCloseAllWindows();
                    ReleaseHeavyResources();
                    return false;
                }

                win.releasedWhenClosed = NO;
                win.level = NSScreenSaverWindowLevel;
                win.collectionBehavior =
                    NSWindowCollectionBehaviorCanJoinAllSpaces |
                    NSWindowCollectionBehaviorFullScreenAuxiliary |
                    NSWindowCollectionBehaviorStationary |
                    NSWindowCollectionBehaviorIgnoresCycle;
                win.opaque = YES;
                win.hasShadow = NO;
                win.backgroundColor = [NSColor blackColor];
                win.acceptsMouseMovedEvents = YES;
                win.hidesOnDeactivate = NO;
                win.animationBehavior = NSWindowAnimationBehaviorNone;
                win.sink = this;

                SwiftShotOverlayWindowDelegate* winDel = [[SwiftShotOverlayWindowDelegate alloc] init];
                winDel.sink = this;
                win.delegate = winDel;

                SwiftShotOverlayView* view = [[SwiftShotOverlayView alloc]
                    initWithFrame:NSMakeRect(0.0, 0.0, frameW, frameH)];
                view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
                view.sink = this;
                view.displayIndex = i;
                win.contentView = view;

                slot.window = win;
                slot.view = view;
                slot.windowDelegate = winDel;

                if (!foundMouseDisplay && NSPointInRect(mouseLoc, winFrame)) {
                    keyIndex = i;
                    foundMouseDisplay = true;
                }
            }

            activeDisplayIndex = keyIndex;
            if (initialFullScreen) {
                allDisplaysMode = false;
                hasSelection = true;
                selection = DisplayLocalBounds(slots[activeDisplayIndex].display);
                UpdateToolbarRects();
            }

            isOpen = true;
            [NSApp activate];

            for (size_t i = 0u; i < slots.size(); ++i) {
                if (i != keyIndex && slots[i].window != nil) {
                    [slots[i].window orderFrontRegardless];
                }
            }
            if (slots[keyIndex].window != nil) {
                [slots[keyIndex].window makeKeyAndOrderFront:nil];
                if (slots[keyIndex].view != nil) {
                    [slots[keyIndex].window makeFirstResponder:slots[keyIndex].view];
                }
            }

            InvalidateAllDisplays();
            return true;
        }
    }

    void CloseSafely() {
        if (modalDialogOpen || closing || !isOpen) {
            return;
        }
        closing = true;
        if (alive) {
            *alive = false;
        }

        // Capture callback before tearing down windows/buffers so synchronous host deletion stays safe.
        auto cb = std::move(onClosed);
        @autoreleasepool {
            ReleaseAndCloseAllWindows();
            ReleaseHeavyResources();
            [[NSCursor arrowCursor] set];
        }

        if (cb) {
            cb();
        }
    }

    void OnWindowCloseRequested() override {
        if (modalDialogOpen) {
            return;
        }
        CloseSafely();
    }

    void SetAllOverlayWindowLevels(NSWindowLevel level) {
        for (auto& slot : slots) {
            if (slot.window != nil) {
                slot.window.level = level;
            }
        }
    }

    void RestoreOverlayWindowsAboveApps() {
        if (!isOpen || closing) {
            return;
        }
        SetAllOverlayWindowLevels(NSScreenSaverWindowLevel);
        for (size_t i = 0u; i < slots.size(); ++i) {
            if (i != activeDisplayIndex && slots[i].window != nil) {
                [slots[i].window orderFrontRegardless];
            }
        }
        if (activeDisplayIndex < slots.size() && slots[activeDisplayIndex].window != nil) {
            [slots[activeDisplayIndex].window makeKeyAndOrderFront:nil];
        }
    }

    void ShowDarkAlert(std::string_view titleUtf8, std::string_view bodyUtf8) {
        auto aliveGuard = alive;
        modalDialogOpen = true;
        SetAllOverlayWindowLevels(NSNormalWindowLevel);
        @autoreleasepool {
            NSAlert* alert = [[NSAlert alloc] init];
            alert.alertStyle = NSAlertStyleWarning;
            alert.messageText = Utf8ToNSString(titleUtf8);
            alert.informativeText = Utf8ToNSString(bodyUtf8);

            NSAppearance* darkAppearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
            if (darkAppearance != nil) {
                alert.window.appearance = darkAppearance;
            }
            alert.window.level = NSModalPanelWindowLevel;
            if (alert.window.contentView != nil) {
                alert.window.contentView.userInterfaceLayoutDirection =
                    NSUserInterfaceLayoutDirectionRightToLeft;
            }
            [alert addButtonWithTitle:Utf8ToNSString("حسنًا")];
            [NSApp activate];
            (void)[alert runModal];
        }
        if (!*aliveGuard) {
            return;
        }
        modalDialogOpen = false;
        RestoreOverlayWindowsAboveApps();
    }

    void ApplyInlineTextStyling(NSTextField* tf) {
        if (tf == nil) {
            return;
        }
        const std::wstring wide = NSStringToWide(tf.stringValue);
        const bool isRtl = ImageExportMac::IsArabicRtlText(wide);
        const NSWritingDirection dir = isRtl
            ? NSWritingDirectionRightToLeft
            : NSWritingDirectionLeftToRight;
        const NSTextAlignment align = isRtl ? NSTextAlignmentRight : NSTextAlignmentLeft;

        tf.baseWritingDirection = dir;
        tf.alignment = align;

        // Match ImageExportMac::DrawAnnotationCG horizontal bounds exactly for both RTL and LTR.
        NSRect frame = tf.frame;
        CGFloat nextX = frame.origin.x;
        CGFloat nextW = frame.size.width;
        if (isRtl) {
            const CGFloat minR = textFieldClipL + 40.0;
            const CGFloat maxR = std::max(minR, textFieldClipR);
            const CGFloat rtlRight = std::clamp(textFieldAnchorX, minR, maxR);
            nextX = textFieldClipL;
            nextW = std::max<CGFloat>(40.0, rtlRight - textFieldClipL);
        } else {
            nextX = std::clamp(
                textFieldAnchorX,
                textFieldClipL,
                std::max(textFieldClipL, textFieldClipR - 40.0));
            nextW = std::max<CGFloat>(40.0, textFieldClipR - nextX);
        }
        if (std::fabs(frame.origin.x - nextX) > 0.5 || std::fabs(frame.size.width - nextW) > 0.5) {
            frame.origin.x = nextX;
            frame.size.width = nextW;
            tf.frame = frame;
        }

        if ([tf.currentEditor isKindOfClass:[NSTextView class]]) {
            NSTextView* editor = static_cast<NSTextView*>(tf.currentEditor);
            if (editor.textContainer != nil) {
                editor.textContainer.containerSize = NSMakeSize(nextW, CGFLOAT_MAX);
            }
            editor.baseWritingDirection = dir;
            if (editor.string != nil && editor.string.length > 0u) {
                [editor setBaseWritingDirection:dir range:NSMakeRange(0u, editor.string.length)];
            }
            editor.alignment = align;
        }
    }

    void ResizeInlineTextFieldHeight(NSTextField* tf) {
        if (tf == nil || textFieldDisplayIndex >= slots.size()) {
            return;
        }
        const IntRect clip = ActiveClipBoundsForDisplay(textFieldDisplayIndex);
        if (clip.empty()) {
            return;
        }
        NSRect frame = tf.frame;
        CGFloat measuredH = 0.0;
        NSText* rawEditor = tf.currentEditor;
        if ([rawEditor isKindOfClass:[NSTextView class]]) {
            NSTextView* editor = static_cast<NSTextView*>(rawEditor);
            if (editor.layoutManager != nil && editor.textContainer != nil) {
                [editor.layoutManager ensureLayoutForTextContainer:editor.textContainer];
                const NSRect used = [editor.layoutManager usedRectForTextContainer:editor.textContainer];
                const NSSize inset = editor.textContainerInset;
                measuredH = std::ceil(used.size.height + inset.height * 2.0);
            }
        }
        if (measuredH <= 0.0 && tf.cell != nil) {
            const NSSize fitSize = [tf.cell cellSizeForBounds:NSMakeRect(0.0, 0.0, frame.size.width, 10000.0)];
            measuredH = std::ceil(fitSize.height);
        }
        const CGFloat minH = std::max<CGFloat>(28.0, std::ceil(static_cast<CGFloat>(textFontSize) * 1.65));
        const CGFloat maxH = std::max<CGFloat>(minH, static_cast<CGFloat>(clip.bottom()) - frame.origin.y);
        frame.size.height = std::clamp(measuredH + 8.0, minH, maxH);
        tf.frame = frame;
    }

    void RemoveInlineTextField(bool restoreFirstResponder) {
        NSTextField* tf = textField;
        const size_t dispIdx = textFieldDisplayIndex;
        textField = nil;
        if (tf != nil) {
            tf.delegate = nil;
            [tf removeFromSuperview];
        }
        if (restoreFirstResponder && dispIdx < slots.size() &&
            slots[dispIdx].window != nil && slots[dispIdx].view != nil) {
            [slots[dispIdx].window makeFirstResponder:slots[dispIdx].view];
        }
    }

    void BeginInlineText(size_t displayIndex, NSPoint pt) {
        CommitInlineText();
        if (displayIndex >= slots.size() || slots[displayIndex].view == nil) {
            return;
        }
        const IntRect clip = ActiveClipBoundsForDisplay(displayIndex);
        if (clip.empty()) {
            return;
        }

        const CGFloat fieldH = std::max<CGFloat>(28.0, std::ceil(static_cast<CGFloat>(textFontSize) * 1.65));
        const CGFloat minX = static_cast<CGFloat>(clip.x);
        const CGFloat minY = static_cast<CGFloat>(clip.y);
        const CGFloat clipR = static_cast<CGFloat>(clip.right());
        const CGFloat anchorX = std::clamp(pt.x, minX, std::max(minX, clipR));
        const CGFloat x = std::clamp(anchorX, minX, std::max(minX, clipR - 40.0));
        const CGFloat maxY = std::max(minY, static_cast<CGFloat>(clip.bottom()) - fieldH);
        const CGFloat y = std::clamp(pt.y, minY, maxY);
        // Initial LTR frame matches DrawAnnotationCG's [x, clipR]; ApplyInlineTextStyling swaps to
        // [clipL, clamp(anchorX, clipL + 40, clipR)] when RTL text is entered.
        const CGFloat fieldW = std::max<CGFloat>(40.0, clipR - x);

        NSTextField* tf = [[NSTextField alloc] initWithFrame:NSMakeRect(x, y, fieldW, fieldH)];
        tf.bordered = NO;
        tf.bezeled = NO;
        tf.drawsBackground = YES;
        tf.focusRingType = NSFocusRingTypeNone;
        tf.editable = YES;
        tf.selectable = YES;
        tf.usesSingleLineMode = NO;
        tf.lineBreakMode = NSLineBreakByWordWrapping;
        tf.maximumNumberOfLines = 0;
        if (tf.cell != nil) {
            tf.cell.wraps = YES;
            tf.cell.scrollable = NO;
        }
        // Match CoreText kCTFontUIFontSystem (regular weight) used in ImageExportMac::DrawAnnotationCG.
        tf.font = [NSFont systemFontOfSize:static_cast<CGFloat>(textFontSize)
                                    weight:NSFontWeightRegular];
        tf.textColor = [NSColor colorWithSRGBRed:static_cast<CGFloat>(activeColor.r) / 255.0
                                           green:static_cast<CGFloat>(activeColor.g) / 255.0
                                            blue:static_cast<CGFloat>(activeColor.b) / 255.0
                                           alpha:1.0];
        if (IsDarkInk(activeColor)) {
            tf.backgroundColor = [NSColor colorWithSRGBRed:0xF2 / 255.0
                                                     green:0xF3 / 255.0
                                                      blue:0xF5 / 255.0
                                                     alpha:0.88];
        } else {
            tf.backgroundColor = [NSColor colorWithSRGBRed:0x1E / 255.0
                                                     green:0x1F / 255.0
                                                      blue:0x22 / 255.0
                                                     alpha:0.78];
        }
        tf.baseWritingDirection = NSWritingDirectionLeftToRight;
        tf.alignment = NSTextAlignmentLeft;
        tf.delegate = slots[displayIndex].view;

        [slots[displayIndex].view addSubview:tf];
        textField = tf;
        textFieldDisplayIndex = displayIndex;
        textFieldAnchorX = anchorX;
        textFieldClipL = minX;
        textFieldClipR = clipR;

        if (slots[displayIndex].window != nil) {
            [slots[displayIndex].window makeKeyAndOrderFront:nil];
            [slots[displayIndex].window makeFirstResponder:tf];
        }
    }

    void CommitInlineText() {
        if (textField == nil) {
            return;
        }
        const size_t dispIdx = textFieldDisplayIndex;
        const NSRect frame = textField.frame;
        std::wstring text = NSStringToWide(textField.stringValue);
        RemoveInlineTextField(true);

        const bool hasNonWhitespace = std::any_of(
            text.begin(),
            text.end(),
            [](wchar_t ch) { return std::iswspace(static_cast<std::wint_t>(ch)) == 0; });

        if (hasNonWhitespace && dispIdx < slots.size()) {
            AnnotationItem item;
            item.tool = ToolKind::Text;
            item.color = activeColor;
            item.fontSize = textFontSize;
            item.start = PointF{
                static_cast<float>(frame.origin.x),
                static_cast<float>(frame.origin.y)};
            item.end = PointF{
                static_cast<float>(frame.origin.x + frame.size.width),
                static_cast<float>(frame.origin.y + frame.size.height)};
            item.text = std::move(text);
            PushAnnotation(dispIdx, std::move(item));
            InvalidateDisplay(dispIdx);
            InvalidateDisplay(activeDisplayIndex);
        }
    }

    void CancelInlineText() {
        if (textField == nil) {
            return;
        }
        RemoveInlineTextField(true);
    }

    void PushAnnotation(size_t displayIndex, AnnotationItem item) {
        if (displayIndex >= slots.size()) {
            return;
        }
        slots[displayIndex].undoStack.Push(std::move(item));
        undoDisplayHistory.push_back(displayIndex);
        redoDisplayHistory.clear();
    }

    bool CanUndo() const noexcept {
        return !undoDisplayHistory.empty();
    }

    bool CanRedo() const noexcept {
        return !redoDisplayHistory.empty();
    }

    void ReplayPixelatesOnDisplay(DisplaySlot& slot) {
        const bool anyPixelateLeft = std::any_of(
            slot.undoStack.Items().begin(),
            slot.undoStack.Items().end(),
            [](const AnnotationItem& item) { return item.tool == ToolKind::Pixelate; });

        if (!anyPixelateLeft) {
            slot.workingBuffer.Clear();
        } else {
            slot.workingBuffer = slot.display.pixels.DeepCopy();
            if (!slot.workingBuffer.empty()) {
                for (const auto& item : slot.undoStack.Items()) {
                    if (item.tool != ToolKind::Pixelate) {
                        continue;
                    }
                    const IntRect logicalRect = IntRect::FromPoints(
                        static_cast<int>(std::lround(item.start.x)),
                        static_cast<int>(std::lround(item.start.y)),
                        static_cast<int>(std::lround(item.end.x)),
                        static_cast<int>(std::lround(item.end.y)));
                    const IntRect pxRect = LogicalRectToPixelRect(logicalRect, slot.display);
                    if (!pxRect.empty()) {
                        PixelateFilter::ApplyInPlace(
                            slot.workingBuffer,
                            pxRect,
                            PixelBlockSizeForDisplay(item.pixelBlockSize, slot.display));
                    }
                }
            }
        }
        (void)RebuildDisplayImage(slot);
    }

    void ExecuteUndo() {
        CommitInlineText();
        if (undoDisplayHistory.empty()) {
            return;
        }
        const size_t dispIdx = undoDisplayHistory.back();
        if (dispIdx >= slots.size()) {
            undoDisplayHistory.pop_back();
            return;
        }
        DisplaySlot& slot = slots[dispIdx];
        if (!slot.undoStack.CanUndo()) {
            undoDisplayHistory.pop_back();
            return;
        }
        const bool wasPixelate = (slot.undoStack.Items().back().tool == ToolKind::Pixelate);
        if (!slot.undoStack.Undo()) {
            return;
        }
        undoDisplayHistory.pop_back();
        redoDisplayHistory.push_back(dispIdx);

        if (wasPixelate) {
            ReplayPixelatesOnDisplay(slot);
        }
        InvalidateDisplay(dispIdx);
        InvalidateDisplay(activeDisplayIndex);
    }

    void ExecuteRedo() {
        CommitInlineText();
        if (redoDisplayHistory.empty()) {
            return;
        }
        const size_t dispIdx = redoDisplayHistory.back();
        if (dispIdx >= slots.size()) {
            redoDisplayHistory.pop_back();
            return;
        }
        DisplaySlot& slot = slots[dispIdx];
        if (!slot.undoStack.Redo()) {
            redoDisplayHistory.pop_back();
            return;
        }
        redoDisplayHistory.pop_back();
        undoDisplayHistory.push_back(dispIdx);

        if (!slot.undoStack.Items().empty() && slot.undoStack.Items().back().tool == ToolKind::Pixelate) {
            if (EnsureWorkingBuffer(slot)) {
                const AnnotationItem& item = slot.undoStack.Items().back();
                const IntRect logicalRect = IntRect::FromPoints(
                    static_cast<int>(std::lround(item.start.x)),
                    static_cast<int>(std::lround(item.start.y)),
                    static_cast<int>(std::lround(item.end.x)),
                    static_cast<int>(std::lround(item.end.y)));
                const IntRect pxRect = LogicalRectToPixelRect(logicalRect, slot.display);
                if (!pxRect.empty()) {
                    PixelateFilter::ApplyInPlace(
                        slot.workingBuffer,
                        pxRect,
                        PixelBlockSizeForDisplay(item.pixelBlockSize, slot.display));
                }
                (void)RebuildDisplayImage(slot);
            }
        }
        InvalidateDisplay(dispIdx);
        InvalidateDisplay(activeDisplayIndex);
    }

    void CycleFullScreen() {
        CommitInlineText();
        isSelecting = false;
        pendingReselect = false;
        isMovingSelection = false;
        activeResizeHandle = -1;
        if (isDrawing) {
            isDrawing = false;
            activeItem.reset();
        }
        colorPopoverOpen = false;
        draggingSv = false;
        draggingHue = false;

        if (activeDisplayIndex >= slots.size()) {
            return;
        }
        const IntRect fullActive = DisplayLocalBounds(slots[activeDisplayIndex].display);

        if (allDisplaysMode) {
            allDisplaysMode = false;
            hasSelection = false;
            selection = IntRect{};
            activeTool.reset();
            ClearAllAnnotationsAndWorkingBuffers();
        } else if (hasSelection && selection == fullActive) {
            if (slots.size() > 1u) {
                allDisplaysMode = true;
                hasSelection = true;
            } else {
                hasSelection = false;
                selection = IntRect{};
                activeTool.reset();
                ClearAllAnnotationsAndWorkingBuffers();
            }
        } else {
            allDisplaysMode = false;
            selection = fullActive;
            hasSelection = !selection.empty();
        }

        UpdateToolbarRects();
        InvalidateAllDisplays();
    }

    CGImageRef ComposeCurrentSelection(bool opaqueBackground) {
        if (slots.empty() || activeDisplayIndex >= slots.size()) {
            return nullptr;
        }
        if (allDisplaysMode) {
            std::vector<CapturedDisplayMac> rawDisplays;
            std::vector<const PixelBuffer*> activeBufs;
            std::vector<std::vector<AnnotationItem>> perDisplayAnn;
            rawDisplays.reserve(slots.size());
            activeBufs.reserve(slots.size());
            perDisplayAnn.reserve(slots.size());

            for (const auto& slot : slots) {
                // Copy display geometry metadata only; activeBufs carries the pixel data.
                CapturedDisplayMac meta{};
                meta.displayId = slot.display.displayId;
                meta.cgBoundsPoints = slot.display.cgBoundsPoints;
                meta.appKitFrameX = slot.display.appKitFrameX;
                meta.appKitFrameY = slot.display.appKitFrameY;
                meta.appKitFrameW = slot.display.appKitFrameW;
                meta.appKitFrameH = slot.display.appKitFrameH;
                meta.backingScale = slot.display.backingScale;
                rawDisplays.push_back(std::move(meta));
                activeBufs.push_back(&ActiveBuffer(slot));
                perDisplayAnn.push_back(slot.undoStack.Items());
            }
            return ImageExportMac::ComposeAllDisplays(
                rawDisplays, activeBufs, perDisplayAnn, opaqueBackground);
        }

        if (!hasSelection || selection.empty()) {
            return nullptr;
        }
        const DisplaySlot& activeSlot = slots[activeDisplayIndex];
        return ImageExportMac::ComposeSingleDisplay(
            activeSlot.display,
            ActiveBuffer(activeSlot),
            selection,
            activeSlot.undoStack.Items());
    }

    void ExecuteCopy() {
        if (modalDialogOpen || (!hasSelection && !allDisplaysMode)) {
            return;
        }
        CommitInlineText();

        ScopedCGImage img(ComposeCurrentSelection(false));
        if (img && ImageExportMac::CopyImageToClipboard(img.ref)) {
            if (onNotify) {
                onNotify("SwiftShot", "نُسخت اللقطة إلى الحافظة");
            }
            CloseSafely();
            return;
        }

        ShowDarkAlert("تعذّر النسخ إلى الحافظة", "أعد المحاولة أو احفظ الصورة في ملف.");
    }

    void ExecuteSave() {
        if (modalDialogOpen || (!hasSelection && !allDisplaysMode)) {
            return;
        }
        CommitInlineText();

        const bool opaqueBg = (settings.defaultFormat == ImageFormat::Jpg);
        ScopedCGImage img(ComposeCurrentSelection(opaqueBg));
        if (!img) {
            ShowDarkAlert("تعذّر حفظ الصورة", "أعد تحديد المنطقة ثم حاول مجددًا.");
            return;
        }

        std::string defaultDirUtf8 = WideToUtf8(settings.saveDirectory);
        if (!defaultDirUtf8.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(defaultDirUtf8), ec);
        }

        bool saved = false;
        bool attemptedWrite = false;
        auto aliveGuard = alive;
        modalDialogOpen = true;
        // Lower overlays before running the out-of-process XPC save panel so macOS never hides it behind them.
        SetAllOverlayWindowLevels(NSNormalWindowLevel);

        @autoreleasepool {
            NSSavePanel* panel = [NSSavePanel savePanel];
            NSAppearance* darkAppearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
            if (darkAppearance != nil) {
                panel.appearance = darkAppearance;
            }
            panel.level = NSModalPanelWindowLevel;
            panel.canCreateDirectories = YES;
            panel.extensionHidden = NO;
            panel.allowsOtherFileTypes = NO;
            panel.allowedContentTypes = (settings.defaultFormat == ImageFormat::Jpg)
                ? @[UTTypeJPEG, UTTypePNG]
                : @[UTTypePNG, UTTypeJPEG];

            const std::string defaultName = BuildDefaultFileNameUtf8(settings.defaultFormat);
            panel.nameFieldStringValue = Utf8ToNSString(defaultName);

            if (!defaultDirUtf8.empty()) {
                NSString* nsDir = Utf8ToNSString(defaultDirUtf8);
                if (nsDir.length > 0u) {
                    panel.directoryURL = [NSURL fileURLWithPath:nsDir isDirectory:YES];
                }
            }

            [NSApp activate];
            const NSModalResponse response = [panel runModal];
            if (!*aliveGuard) {
                return;
            }
            modalDialogOpen = false;

            if (response == NSModalResponseOK && panel.URL != nil) {
                const char* fsRep = [panel.URL fileSystemRepresentation];
                if (fsRep != nullptr && *fsRep != '\0') {
                    attemptedWrite = true;
                    const std::filesystem::path savePath(fsRep);
                    ImageFormat fmt = settings.defaultFormat;
                    std::string ext = savePath.extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) {
                        return static_cast<char>(std::tolower(ch));
                    });
                    if (ext == ".jpg" || ext == ".jpeg") {
                        fmt = ImageFormat::Jpg;
                    } else if (ext == ".png") {
                        fmt = ImageFormat::Png;
                    }
                    if (allDisplaysMode && fmt != settings.defaultFormat) {
                        // Recompose so misaligned display gaps match the chosen format (transparent PNG vs black JPG).
                        const bool nextOpaqueBg = (fmt == ImageFormat::Jpg);
                        ScopedCGImage recomposed(ComposeCurrentSelection(nextOpaqueBg));
                        saved = recomposed
                            ? ImageExportMac::SaveImageAtomic(recomposed.ref, savePath, fmt)
                            : false;
                    } else {
                        saved = ImageExportMac::SaveImageAtomic(img.ref, savePath, fmt);
                    }
                } else {
                    attemptedWrite = true;
                    saved = false;
                }
            }
        }

        if (saved) {
            if (onNotify) {
                onNotify("SwiftShot", "حُفظت اللقطة");
            }
            CloseSafely();
            return;
        }

        if (attemptedWrite) {
            ShowDarkAlert("تعذّر حفظ الصورة", "تحقّق من المساحة المتاحة وصلاحية الكتابة في المجلد المختار.");
            return;
        }

        RestoreOverlayWindowsAboveApps();
        InvalidateAllDisplays();
    }

    int HitTestVerticalBar(int x, int y) const noexcept {
        if (!verticalBarRect.Contains(x, y)) {
            return -1;
        }
        const int lx = x - verticalBarRect.x;
        const int ly = y - verticalBarRect.y;
        if (lx < kVertPadX || lx >= kVertPadX + kBtnSize) {
            return -1;
        }
        for (int i = 0; i < kVertButtonCount; ++i) {
            const int by = VerticalButtonTop(i);
            if (ly >= by && ly < by + kBtnSize) {
                return i;
            }
        }
        return -1;
    }

    int HitTestHorizontalBar(int x, int y) const noexcept {
        if (!horizontalBarRect.Contains(x, y)) {
            return -1;
        }
        const int lx = x - horizontalBarRect.x;
        const int ly = y - horizontalBarRect.y;
        if (ly < kHorizPad || ly >= kHorizPad + kBtnSize) {
            return -1;
        }
        for (int i = 0; i < kHorizButtonCount; ++i) {
            const int bx = HorizontalButtonLeft(i);
            if (lx >= bx && lx < bx + kBtnSize) {
                return i;
            }
        }
        return -1;
    }

    int HitTestColorPreset(int x, int y) const noexcept {
        if (!colorPopoverOpen || !colorPopoverRect.Contains(x, y)) {
            return -1;
        }
        const int lx = (x - colorPopoverRect.x) - kPresetStartX;
        const int ly = (y - colorPopoverRect.y) - kPresetStartY;
        if (lx < 0 || ly < 0 || ly >= kPresetSize) {
            return -1;
        }
        const int stride = kPresetSize + kPresetGap;
        const int col = lx / stride;
        if (col < 0 || col >= static_cast<int>(kQuickPresets.size())) {
            return -1;
        }
        if ((lx % stride) >= kPresetSize) {
            return -1;
        }
        return col;
    }

    int HitTestResizeHandle(int x, int y) const noexcept {
        if (!hasSelection || allDisplaysMode || selection.empty()) {
            return -1;
        }
        const int l = selection.x;
        const int t = selection.y;
        const int r = selection.right();
        const int b = selection.bottom();

        const int inX = std::min(kMaxInwardGrab, selection.width / 4);
        const int inY = std::min(kMaxInwardGrab, selection.height / 4);

        // Check 4 corners first so corners always take priority over edges.
        if (x >= l - kCornerOutGrab && x <= l + inX && y >= t - kCornerOutGrab && y <= t + inY) return 0; // Top-Left
        if (x >= r - inX && x <= r + kCornerOutGrab && y >= t - kCornerOutGrab && y <= t + inY) return 2; // Top-Right
        if (x >= r - inX && x <= r + kCornerOutGrab && y >= b - inY && y <= b + kCornerOutGrab) return 4; // Bottom-Right
        if (x >= l - kCornerOutGrab && x <= l + inX && y >= b - inY && y <= b + kCornerOutGrab) return 6; // Bottom-Left

        // Check full length of all 4 edges.
        if (x >= l && x <= r && y >= t - kEdgeOutGrab && y <= t + inY) return 1; // Top
        if (y >= t && y <= b && x >= r - inX && x <= r + kEdgeOutGrab) return 3; // Right
        if (x >= l && x <= r && y >= b - inY && y <= b + kEdgeOutGrab) return 5; // Bottom
        if (y >= t && y <= b && x >= l - kEdgeOutGrab && x <= l + inX) return 7; // Left
        return -1;
    }

    void UpdateCursor(size_t displayIndex, NSPoint pt) {
        if (!isOpen || modalDialogOpen) {
            return;
        }
        const int x = static_cast<int>(std::lround(pt.x));
        const int y = static_cast<int>(std::lround(pt.y));

        if (isMovingSelection) {
            [[NSCursor closedHandCursor] set];
            return;
        }

        if (displayIndex == activeDisplayIndex && (hasSelection || allDisplaysMode) && !isSelecting) {
            if (verticalBarRect.Contains(x, y) ||
                horizontalBarRect.Contains(x, y) ||
                (colorPopoverOpen && colorPopoverRect.Contains(x, y))) {
                [[NSCursor arrowCursor] set];
                return;
            }
        }

        if (displayIndex == activeDisplayIndex && hasSelection && !allDisplaysMode) {
            const int handle = (activeResizeHandle >= 0) ? activeResizeHandle : HitTestResizeHandle(x, y);
            if (handle >= 0) {
                switch (handle) {
                    case 1:
                    case 5:
                        [[NSCursor resizeUpDownCursor] set];
                        return;
                    case 3:
                    case 7:
                        [[NSCursor resizeLeftRightCursor] set];
                        return;
                    default:
                        // Public diagonal resize cursors require macOS 15+; keep macOS 14+ safe.
                        [[NSCursor crosshairCursor] set];
                        return;
                }
            }
        }

        const IntRect clip = ActiveClipBoundsForDisplay(displayIndex);
        if (!clip.empty() && clip.Contains(x, y)) {
            if (activeTool.has_value()) {
                if (*activeTool == ToolKind::Text) {
                    [[NSCursor IBeamCursor] set];
                } else {
                    [[NSCursor crosshairCursor] set];
                }
                return;
            }
            if (!allDisplaysMode) {
                [[NSCursor openHandCursor] set];
                return;
            }
        }

        [[NSCursor crosshairCursor] set];
    }

    void OnCursorUpdate(size_t displayIndex, NSPoint pt) override {
        UpdateCursor(displayIndex, pt);
    }

    void DrawSelectionBadge(CGContextRef ctx, CGRect dispBounds, CGRect anchorRect, int pxW, int pxH) {
        NSString* text = [NSString stringWithFormat:@"%d × %d", pxW, pxH];
        NSFont* font = [NSFont monospacedDigitSystemFontOfSize:11.0 weight:NSFontWeightSemibold];
        NSColor* fg = [NSColor colorWithSRGBRed:0xF2 / 255.0
                                          green:0xF3 / 255.0
                                           blue:0xF5 / 255.0
                                          alpha:1.0];
        NSMutableParagraphStyle* para = [[NSMutableParagraphStyle alloc] init];
        para.alignment = NSTextAlignmentCenter;
        NSDictionary* attrs = @{
            NSFontAttributeName: font,
            NSForegroundColorAttributeName: fg,
            NSParagraphStyleAttributeName: para,
        };
        const NSSize textSize = [text sizeWithAttributes:attrs];
        const CGFloat badgeW = std::max<CGFloat>(74.0, std::ceil(textSize.width) + 16.0);
        constexpr CGFloat badgeH = 22.0;
        constexpr CGFloat margin = 4.0;

        const CGFloat bx = std::clamp(
            anchorRect.origin.x,
            margin,
            std::max(margin, dispBounds.size.width - badgeW - margin));
        CGFloat by = anchorRect.origin.y - badgeH - 6.0;
        if (by < margin) {
            by = anchorRect.origin.y + 6.0;
        }
        by = std::clamp(by, margin, std::max(margin, dispBounds.size.height - badgeH - margin));

        const CGRect pillRect = CGRectMake(bx, by, badgeW, badgeH);
        FillRoundedRect(ctx, pillRect, 5.0, 0x1E1F22u, 0.92);
        StrokeRoundedRect(ctx, pillRect, 5.0, 0x383A40u, 1.0, 1.0);

        const NSRect drawRect = NSMakeRect(
            bx,
            by + (badgeH - textSize.height) * 0.5,
            badgeW,
            textSize.height);
        [text drawInRect:drawRect withAttributes:attrs];
    }

    void DrawVerticalToolbar(CGContextRef ctx) {
        const CGRect bar = ToCGRect(verticalBarRect);
        FillRoundedRect(ctx, bar, 8.0, 0x2B2D31u, 0.96);
        StrokeRoundedRect(ctx, bar, 8.0, 0x1E1F22u, 1.0, 1.0);

        for (int i = 0; i < kVertButtonCount; ++i) {
            const CGFloat bx = bar.origin.x + static_cast<CGFloat>(kVertPadX);
            const CGFloat by = bar.origin.y + static_cast<CGFloat>(VerticalButtonTop(i));
            const CGRect btn = CGRectMake(bx, by, static_cast<CGFloat>(kBtnSize), static_cast<CGFloat>(kBtnSize));

            if (i == 7) {
                const CGFloat sepY = by - static_cast<CGFloat>(kVertSepGap) * 0.5;
                CGContextSaveGState(ctx);
                SetStrokeHex(ctx, 0x1E1F22u, 1.0);
                CGContextSetLineWidth(ctx, 1.0);
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, bar.origin.x + 6.0, sepY);
                CGContextAddLineToPoint(ctx, CGRectGetMaxX(bar) - 6.0, sepY);
                CGContextStrokePath(ctx);
                CGContextRestoreGState(ctx);
            }

            const bool isActive =
                (i < 7 && activeTool.has_value() && static_cast<int>(*activeTool) == i) ||
                (i == 7 && colorPopoverOpen);
            const bool isHover = (hoverVIndex == i);

            const CGRect pill = CGRectInset(btn, 2.0, 2.0);
            if (isActive) {
                FillRoundedRect(ctx, pill, 6.0, 0x5865F2u, 0.32);
                StrokeRoundedRect(ctx, pill, 6.0, 0x5865F2u, 1.0, 1.0);
            } else if (isHover) {
                FillRoundedRect(ctx, pill, 6.0, 0x383A40u, 1.0);
            }

            if (i < 7) {
                DrawToolGlyphCG(ctx, i, btn, isActive);
            } else {
                const CGRect swatch = CGRectInset(btn, 7.0, 7.0);
                FillRoundedRectRgba(ctx, swatch, 4.0, activeColor, 1.0);
                StrokeRoundedRect(ctx, swatch, 4.0, 0xF2F3F5u, 1.4, 1.0);
            }
        }
    }

    void DrawHorizontalToolbar(CGContextRef ctx) {
        const CGRect bar = ToCGRect(horizontalBarRect);
        FillRoundedRect(ctx, bar, 8.0, 0x2B2D31u, 0.96);
        StrokeRoundedRect(ctx, bar, 8.0, 0x1E1F22u, 1.0, 1.0);

        const bool undoEnabled = CanUndo();
        const bool redoEnabled = CanRedo();
        const bool activeFullScreen =
            allDisplaysMode ||
            (hasSelection && activeDisplayIndex < slots.size() &&
             selection == DisplayLocalBounds(slots[activeDisplayIndex].display));

        for (int i = 0; i < kHorizButtonCount; ++i) {
            const CGFloat bx = bar.origin.x + static_cast<CGFloat>(HorizontalButtonLeft(i));
            const CGFloat by = bar.origin.y + static_cast<CGFloat>(kHorizPad);
            const CGRect btn = CGRectMake(bx, by, static_cast<CGFloat>(kBtnSize), static_cast<CGFloat>(kBtnSize));

            if (i == 5) {
                const CGFloat sepX = bx - static_cast<CGFloat>(kHorizSepGap) * 0.5;
                CGContextSaveGState(ctx);
                SetStrokeHex(ctx, 0x1E1F22u, 1.0);
                CGContextSetLineWidth(ctx, 1.0);
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, sepX, bar.origin.y + 7.0);
                CGContextAddLineToPoint(ctx, sepX, CGRectGetMaxY(bar) - 7.0);
                CGContextStrokePath(ctx);
                CGContextRestoreGState(ctx);
            }

            const bool enabled = (i == 0) ? undoEnabled : (i == 1) ? redoEnabled : true;
            const bool isHover = enabled && (hoverHIndex == i);
            const bool isDangerHover = (i == 5 && isHover);
            const bool isFsAccent = (i == 2 && activeFullScreen);

            const CGRect pill = CGRectInset(btn, 2.0, 2.0);
            if (isDangerHover) {
                FillRoundedRect(ctx, pill, 6.0, 0xDA373Cu, 0.92);
            } else if (isFsAccent) {
                FillRoundedRect(ctx, pill, 6.0, 0x5865F2u, 0.32);
                StrokeRoundedRect(ctx, pill, 6.0, 0x5865F2u, 1.0, 1.0);
            } else if (isHover) {
                FillRoundedRect(ctx, pill, 6.0, 0x383A40u, 1.0);
            }

            DrawActionGlyphCG(ctx, i, btn, enabled, isFsAccent, isDangerHover);
        }
    }

    void DrawColorPopover(CGContextRef ctx) {
        EnsureColorPickerImages();
        const CGRect card = ToCGRect(colorPopoverRect);
        FillRoundedRect(ctx, card, 10.0, 0x2B2D31u, 0.98);
        StrokeRoundedRect(ctx, card, 10.0, 0x1E1F22u, 1.2, 1.0);

        const CGRect svRect = CGRectMake(
            card.origin.x + static_cast<CGFloat>(kSvX),
            card.origin.y + static_cast<CGFloat>(kSvY),
            static_cast<CGFloat>(kSvW),
            static_cast<CGFloat>(kSvH));
        if (svImage != nullptr) {
            CGContextSaveGState(ctx);
            CGContextSetInterpolationQuality(ctx, kCGInterpolationMedium);
            DrawCGImageFlipped(ctx, svRect, svImage);
            CGContextRestoreGState(ctx);
        }
        SetStrokeHex(ctx, 0x1E1F22u, 1.0);
        CGContextSetLineWidth(ctx, 1.0);
        CGContextStrokeRect(ctx, svRect);

        // SV crosshair indicator.
        const CGFloat cx = svRect.origin.x + static_cast<CGFloat>(pickerSat) * svRect.size.width;
        const CGFloat cy = svRect.origin.y + static_cast<CGFloat>(1.0f - pickerVal) * svRect.size.height;
        CGContextSaveGState(ctx);
        SetStrokeHex(ctx, 0x000000u, 0.78);
        CGContextSetLineWidth(ctx, 2.2);
        CGContextStrokeEllipseInRect(ctx, CGRectMake(cx - 5.5, cy - 5.5, 11.0, 11.0));
        SetStrokeHex(ctx, 0xF2F3F5u, 1.0);
        CGContextSetLineWidth(ctx, 1.5);
        CGContextStrokeEllipseInRect(ctx, CGRectMake(cx - 5.0, cy - 5.0, 10.0, 10.0));
        CGContextRestoreGState(ctx);

        // Vertical Hue strip.
        const CGRect hueRect = CGRectMake(
            card.origin.x + static_cast<CGFloat>(kHueX),
            card.origin.y + static_cast<CGFloat>(kHueY),
            static_cast<CGFloat>(kHueW),
            static_cast<CGFloat>(kHueH));
        if (hueImage != nullptr) {
            CGContextSaveGState(ctx);
            CGContextSetInterpolationQuality(ctx, kCGInterpolationMedium);
            DrawCGImageFlipped(ctx, hueRect, hueImage);
            CGContextRestoreGState(ctx);
        }
        SetStrokeHex(ctx, 0x1E1F22u, 1.0);
        CGContextSetLineWidth(ctx, 1.0);
        CGContextStrokeRect(ctx, hueRect);

        const CGFloat hy = hueRect.origin.y + (static_cast<CGFloat>(pickerHue) / 360.0) * hueRect.size.height;
        const CGRect thumb = CGRectMake(hueRect.origin.x - 2.0, hy - 2.5, hueRect.size.width + 4.0, 5.0);
        StrokeRoundedRect(ctx, thumb, 2.0, 0xF2F3F5u, 1.6, 1.0);

        // 8 quick preset swatches.
        for (size_t i = 0u; i < kQuickPresets.size(); ++i) {
            const CGRect sw = CGRectMake(
                card.origin.x + static_cast<CGFloat>(kPresetStartX + static_cast<int>(i) * (kPresetSize + kPresetGap)),
                card.origin.y + static_cast<CGFloat>(kPresetStartY),
                static_cast<CGFloat>(kPresetSize),
                static_cast<CGFloat>(kPresetSize));
            FillRoundedRectRgba(ctx, sw, 4.0, kQuickPresets[i], 1.0);
            const bool selected = (kQuickPresets[i] == activeColor) || (hoverPresetIndex == static_cast<int>(i));
            StrokeRoundedRect(ctx, sw, 4.0, selected ? 0xF2F3F5u : 0x1E1F22u, selected ? 1.5 : 1.0, 1.0);
        }

        // Active swatch preview & hex readout.
        const CGRect preview = CGRectMake(
            card.origin.x + static_cast<CGFloat>(kPreviewX),
            card.origin.y + static_cast<CGFloat>(kPreviewY),
            static_cast<CGFloat>(kPreviewSize),
            static_cast<CGFloat>(kPreviewSize));
        FillRoundedRectRgba(ctx, preview, 4.0, activeColor, 1.0);
        StrokeRoundedRect(ctx, preview, 4.0, 0xF2F3F5u, 1.2, 1.0);

        const std::string hexStr = activeColor.ToHex();
        NSString* hexNs = Utf8ToNSString(hexStr);
        NSFont* hexFont = [NSFont monospacedSystemFontOfSize:12.0 weight:NSFontWeightMedium];
        NSColor* hexColor = [NSColor colorWithSRGBRed:0xF2 / 255.0
                                                green:0xF3 / 255.0
                                                 blue:0xF5 / 255.0
                                                alpha:1.0];
        NSDictionary* attrs = @{
            NSFontAttributeName: hexFont,
            NSForegroundColorAttributeName: hexColor,
        };
        const NSSize textSize = [hexNs sizeWithAttributes:attrs];
        const NSRect hexRect = NSMakeRect(
            card.origin.x + static_cast<CGFloat>(kHexX),
            card.origin.y + static_cast<CGFloat>(kHexY) + (static_cast<CGFloat>(kHexH) - textSize.height) * 0.5,
            static_cast<CGFloat>(kHexW),
            textSize.height);
        [hexNs drawInRect:hexRect withAttributes:attrs];
    }

    void DrawDisplay(size_t displayIndex, CGContextRef ctx, CGRect bounds) override {
        if (displayIndex >= slots.size()) {
            return;
        }
        const DisplaySlot& slot = slots[displayIndex];

        CGContextSaveGState(ctx);
        SetFillHex(ctx, 0x000000u, 1.0);
        CGContextFillRect(ctx, bounds);

        if (slot.cachedImage != nullptr) {
            CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
            DrawCGImageFlipped(ctx, bounds, slot.cachedImage);
        }

        const bool displayActiveSelection = allDisplaysMode || (hasSelection && displayIndex == activeDisplayIndex);
        if (!displayActiveSelection) {
            SetFillHex(ctx, 0x000000u, 0.48);
            CGContextFillRect(ctx, bounds);
            CGContextRestoreGState(ctx);
            return;
        }

        const IntRect clipRect = allDisplaysMode ? DisplayLocalBounds(slot.display) : selection;
        if (!allDisplaysMode && !selection.empty()) {
            const CGFloat fullW = bounds.size.width;
            const CGFloat fullH = bounds.size.height;
            const CGFloat sx1 = static_cast<CGFloat>(selection.x);
            const CGFloat sy1 = static_cast<CGFloat>(selection.y);
            const CGFloat sx2 = static_cast<CGFloat>(selection.right());
            const CGFloat sy2 = static_cast<CGFloat>(selection.bottom());

            SetFillHex(ctx, 0x000000u, 0.48);
            CGContextFillRect(ctx, CGRectMake(0.0, 0.0, fullW, sy1));
            CGContextFillRect(ctx, CGRectMake(0.0, sy2, fullW, std::max<CGFloat>(0.0, fullH - sy2)));
            CGContextFillRect(ctx, CGRectMake(0.0, sy1, sx1, static_cast<CGFloat>(selection.height)));
            CGContextFillRect(ctx, CGRectMake(sx2, sy1, std::max<CGFloat>(0.0, fullW - sx2), static_cast<CGFloat>(selection.height)));
        }

        // Render committed annotations & active drag preview clipped to active bounds.
        if (!clipRect.empty()) {
            CGContextSaveGState(ctx);
            CGContextClipToRect(ctx, ToCGRect(clipRect));

            for (const auto& item : slot.undoStack.Items()) {
                if (item.tool != ToolKind::Pixelate) {
                    ImageExportMac::DrawAnnotationCG(ctx, item, 0.0f, 0.0f, clipRect);
                }
            }

            if (isDrawing && drawingDisplayIndex == displayIndex && activeItem.has_value()) {
                if (activeItem->tool == ToolKind::Pixelate) {
                    const IntRect pr = IntRect::FromPoints(
                        static_cast<int>(std::lround(activeItem->start.x)),
                        static_cast<int>(std::lround(activeItem->start.y)),
                        static_cast<int>(std::lround(activeItem->end.x)),
                        static_cast<int>(std::lround(activeItem->end.y)));
                    const CGRect prCg = ToCGRect(pr);
                    SetFillHex(ctx, 0x5865F2u, 0.25);
                    CGContextFillRect(ctx, prCg);
                    SetStrokeHex(ctx, 0x5865F2u, 0.95);
                    CGContextSetLineWidth(ctx, 1.5);
                    const CGFloat dashes[2] = {4.0, 3.0};
                    CGContextSetLineDash(ctx, 0.0, dashes, 2u);
                    CGContextStrokeRect(ctx, prCg);
                    CGContextSetLineDash(ctx, 0.0, nullptr, 0u);
                } else {
                    ImageExportMac::DrawAnnotationCG(ctx, *activeItem, 0.0f, 0.0f, clipRect);
                }
            }

            CGContextRestoreGState(ctx);
        }

        // Selection frame, handles, and Retina pixel dimension badge.
        if (allDisplaysMode) {
            CGContextSaveGState(ctx);
            const CGRect borderRect = CGRectInset(bounds, 0.75, 0.75);
            SetStrokeHex(ctx, 0x5865F2u, 0.90);
            CGContextSetLineWidth(ctx, 1.5);
            CGContextStrokeRect(ctx, borderRect);
            SetStrokeHex(ctx, 0xF2F3F5u, 0.92);
            const CGFloat dashes[2] = {6.0, 4.0};
            CGContextSetLineDash(ctx, 0.0, dashes, 2u);
            CGContextStrokeRect(ctx, borderRect);
            CGContextRestoreGState(ctx);

            if (displayIndex == activeDisplayIndex) {
                int totalPxW = 0;
                int totalPxH = 0;
                ComputeAllDisplaysPixelSize(totalPxW, totalPxH);
                DrawSelectionBadge(ctx, bounds, CGRectMake(8.0, 8.0, bounds.size.width - 16.0, bounds.size.height - 16.0), totalPxW, totalPxH);
            }
        } else if (!selection.empty()) {
            const CGRect selCg = ToCGRect(selection);
            CGContextSaveGState(ctx);
            SetStrokeHex(ctx, 0x5865F2u, 0.92);
            CGContextSetLineWidth(ctx, 1.5);
            CGContextStrokeRect(ctx, selCg);
            SetStrokeHex(ctx, 0xF2F3F5u, 0.96);
            const CGFloat dashes[2] = {5.0, 3.0};
            CGContextSetLineDash(ctx, 0.0, dashes, 2u);
            CGContextStrokeRect(ctx, selCg);
            CGContextSetLineDash(ctx, 0.0, nullptr, 0u);
            CGContextRestoreGState(ctx);

            const CGFloat sx1 = selCg.origin.x;
            const CGFloat sy1 = selCg.origin.y;
            const CGFloat sx2 = CGRectGetMaxX(selCg);
            const CGFloat sy2 = CGRectGetMaxY(selCg);
            const CGFloat mx = (sx1 + sx2) * 0.5;
            const CGFloat my = (sy1 + sy2) * 0.5;
            const std::array<CGPoint, 8> handles = {{
                {sx1, sy1}, {mx, sy1}, {sx2, sy1},
                {sx2, my},
                {sx2, sy2}, {mx, sy2}, {sx1, sy2},
                {sx1, my},
            }};
            const CGFloat half = kHandleSize * 0.5;
            for (const auto& h : handles) {
                const CGRect hr = CGRectMake(h.x - half, h.y - half, kHandleSize, kHandleSize);
                SetFillHex(ctx, 0xF2F3F5u, 1.0);
                CGContextFillRect(ctx, hr);
                SetStrokeHex(ctx, 0x5865F2u, 1.0);
                CGContextSetLineWidth(ctx, 1.2);
                CGContextStrokeRect(ctx, hr);
            }

            const IntRect pxSel = LogicalRectToPixelRect(selection, slot.display);
            DrawSelectionBadge(ctx, bounds, selCg, pxSel.width, pxSel.height);
        }

        // Toolbars & HSV color popover on active display.
        if (displayIndex == activeDisplayIndex && !isSelecting && !verticalBarRect.empty() && !horizontalBarRect.empty()) {
            DrawVerticalToolbar(ctx);
            DrawHorizontalToolbar(ctx);
            if (colorPopoverOpen) {
                DrawColorPopover(ctx);
            }
        }

        CGContextRestoreGState(ctx);
    }

    void OnMouseDown(size_t displayIndex, NSPoint pt) override {
        if (!isOpen || modalDialogOpen || displayIndex >= slots.size()) {
            return;
        }
        const int x = static_cast<int>(std::lround(pt.x));
        const int y = static_cast<int>(std::lround(pt.y));
        dragStart = PointF{static_cast<float>(pt.x), static_cast<float>(pt.y)};

        // Color popover handles clicks inside itself first.
        if (colorPopoverOpen) {
            if (displayIndex == activeDisplayIndex && colorPopoverRect.Contains(x, y)) {
                const int lx = x - colorPopoverRect.x;
                const int ly = y - colorPopoverRect.y;
                const IntRect svLocal{kSvX, kSvY, kSvW, kSvH};
                const IntRect hueLocal{kHueX, kHueY, kHueW, kHueH};
                const int presetIdx = HitTestColorPreset(x, y);

                if (svLocal.Contains(lx, ly)) {
                    draggingSv = true;
                    UpdateColorFromSvPoint(pt);
                } else if (hueLocal.Contains(lx, ly)) {
                    draggingHue = true;
                    UpdateColorFromHuePoint(pt);
                } else if (presetIdx >= 0) {
                    ApplyColorChange(kQuickPresets[static_cast<size_t>(presetIdx)], true);
                }
                return;
            }
            // Clicking anywhere outside the popover dismisses it ONLY (no drawing or reselect).
            colorPopoverOpen = false;
            draggingSv = false;
            draggingHue = false;
            InvalidateDisplay(activeDisplayIndex);
            return;
        }

        // Vertical & horizontal toolbars on the active display.
        if (displayIndex == activeDisplayIndex && (hasSelection || allDisplaysMode)) {
            if (verticalBarRect.Contains(x, y)) {
                const int idx = HitTestVerticalBar(x, y);
                if (idx >= 0) {
                    CommitInlineText();
                    if (idx < 7) {
                        const auto clicked = static_cast<ToolKind>(idx);
                        if (activeTool == clicked) {
                            activeTool.reset();
                        } else {
                            activeTool = clicked;
                        }
                    } else if (idx == 7) {
                        colorPopoverOpen = !colorPopoverOpen;
                    }
                    InvalidateDisplay(activeDisplayIndex);
                }
                UpdateCursor(displayIndex, pt);
                return;
            }

            if (horizontalBarRect.Contains(x, y)) {
                const int idx = HitTestHorizontalBar(x, y);
                if (idx >= 0) {
                    CommitInlineText();
                    switch (idx) {
                        case 0: ExecuteUndo(); break;
                        case 1: ExecuteRedo(); break;
                        case 2: CycleFullScreen(); break;
                        case 3: ExecuteCopy(); break;
                        case 4: ExecuteSave(); break;
                        case 5: CloseSafely(); break;
                        default: break;
                    }
                }
                return;
            }
        }

        if (textField != nil) {
            CommitInlineText();
        }

        // If no selection yet, start dragging fresh selection on the clicked display.
        if (!hasSelection && !allDisplaysMode) {
            activeDisplayIndex = displayIndex;
            isSelecting = true;
            selection = IntRect{x, y, 0, 0};
            UpdateToolbarRects();
            InvalidateAllDisplays();
            UpdateCursor(displayIndex, pt);
            return;
        }

        // All-displays mode: drawing is scoped directly to whichever display the user clicks.
        if (allDisplaysMode) {
            const IntRect dispBounds = DisplayLocalBounds(slots[displayIndex].display);
            if (activeTool.has_value() && dispBounds.Contains(x, y)) {
                if (*activeTool == ToolKind::Text) {
                    BeginInlineText(displayIndex, pt);
                    return;
                }
                BeginDrawingStroke(displayIndex, pt);
                return;
            }
            // No active tool in all-displays mode: arm drag-to-reselect into single-display mode.
            pendingReselect = true;
            pendingReselectDisplay = displayIndex;
            return;
        }

        // Single-display mode: resize handles/edges always beat drawing or moving.
        if (displayIndex == activeDisplayIndex) {
            const int handle = HitTestResizeHandle(x, y);
            if (handle >= 0) {
                activeResizeHandle = handle;
                dragInitialSelection = selection;
                UpdateCursor(displayIndex, pt);
                return;
            }

            if (activeTool.has_value() && selection.Contains(x, y)) {
                if (*activeTool == ToolKind::Text) {
                    BeginInlineText(displayIndex, pt);
                    return;
                }
                BeginDrawingStroke(displayIndex, pt);
                return;
            }

            if (selection.Contains(x, y)) {
                isMovingSelection = true;
                dragInitialSelection = selection;
                UpdateCursor(displayIndex, pt);
                return;
            }
        }

        // Outside selection (including on another display): defer reselect until drag >= 4 pt in either axis.
        pendingReselect = true;
        pendingReselectDisplay = displayIndex;
    }

    void BeginDrawingStroke(size_t displayIndex, NSPoint pt) {
        isDrawing = true;
        drawingDisplayIndex = displayIndex;

        AnnotationItem item;
        item.tool = *activeTool;
        item.color = activeColor;
        item.strokeWidth = (*activeTool == ToolKind::Highlighter) ? highlighterWidth : strokeWidth;
        item.fontSize = textFontSize;
        item.pixelBlockSize = pixelBlockSize;
        item.start = PointF{static_cast<float>(pt.x), static_cast<float>(pt.y)};
        item.end = item.start;
        if (item.tool == ToolKind::Pen || item.tool == ToolKind::Highlighter) {
            item.points.push_back(item.start);
        }
        activeItem = std::move(item);
        InvalidateDisplay(displayIndex);
    }

    void OnMouseDragged(size_t displayIndex, NSPoint pt) override {
        if (!isOpen || modalDialogOpen || displayIndex >= slots.size()) {
            return;
        }

        if (draggingSv) {
            UpdateColorFromSvPoint(pt);
            return;
        }
        if (draggingHue) {
            UpdateColorFromHuePoint(pt);
            return;
        }

        if (pendingReselect) {
            const size_t targetDisp = pendingReselectDisplay;
            const IntRect bounds = DisplayLocalBounds(slots[targetDisp].display);
            const int cx = std::clamp(static_cast<int>(std::lround(pt.x)), 0, bounds.width);
            const int cy = std::clamp(static_cast<int>(std::lround(pt.y)), 0, bounds.height);
            const int startX = std::clamp(static_cast<int>(std::lround(dragStart.x)), 0, bounds.width);
            const int startY = std::clamp(static_cast<int>(std::lround(dragStart.y)), 0, bounds.height);
            if (std::abs(cx - startX) < kReselectThresholdPt &&
                std::abs(cy - startY) < kReselectThresholdPt) {
                return;
            }
            pendingReselect = false;
            allDisplaysMode = false;
            ClearAllAnnotationsAndWorkingBuffers();
            activeDisplayIndex = targetDisp;
            isSelecting = true;
            selection = IntRect::FromPoints(startX, startY, cx, cy);
            hasSelection = !selection.empty();
            UpdateToolbarRects();
            InvalidateAllDisplays();
            UpdateCursor(targetDisp, pt);
            return;
        }

        if (isSelecting) {
            const IntRect bounds = DisplayLocalBounds(slots[activeDisplayIndex].display);
            const int cx = std::clamp(static_cast<int>(std::lround(pt.x)), 0, bounds.width);
            const int cy = std::clamp(static_cast<int>(std::lround(pt.y)), 0, bounds.height);
            const int sx = std::clamp(static_cast<int>(std::lround(dragStart.x)), 0, bounds.width);
            const int sy = std::clamp(static_cast<int>(std::lround(dragStart.y)), 0, bounds.height);
            selection = IntRect::FromPoints(sx, sy, cx, cy);
            hasSelection = !selection.empty();
            UpdateToolbarRects();
            InvalidateDisplay(activeDisplayIndex);
            return;
        }

        if (activeResizeHandle >= 0) {
            const IntRect bounds = DisplayLocalBounds(slots[activeDisplayIndex].display);
            const int cx = std::clamp(static_cast<int>(std::lround(pt.x)), 0, bounds.width);
            const int cy = std::clamp(static_cast<int>(std::lround(pt.y)), 0, bounds.height);
            int l = dragInitialSelection.x;
            int t = dragInitialSelection.y;
            int r = dragInitialSelection.right();
            int b = dragInitialSelection.bottom();
            switch (activeResizeHandle) {
                case 0: l = cx; t = cy; break;
                case 1: t = cy; break;
                case 2: r = cx; t = cy; break;
                case 3: r = cx; break;
                case 4: r = cx; b = cy; break;
                case 5: b = cy; break;
                case 6: l = cx; b = cy; break;
                case 7: l = cx; break;
                default: break;
            }
            const IntRect next = IntRect::FromPoints(l, t, r, b);
            if (next.width >= kMinSelectionSide && next.height >= kMinSelectionSide) {
                selection = next;
                UpdateToolbarRects();
                InvalidateDisplay(activeDisplayIndex);
            }
            UpdateCursor(activeDisplayIndex, pt);
            return;
        }

        if (isMovingSelection) {
            const IntRect bounds = DisplayLocalBounds(slots[activeDisplayIndex].display);
            const int dx = static_cast<int>(std::lround(pt.x - static_cast<CGFloat>(dragStart.x)));
            const int dy = static_cast<int>(std::lround(pt.y - static_cast<CGFloat>(dragStart.y)));
            selection.x = std::clamp(
                dragInitialSelection.x + dx,
                0,
                std::max(0, bounds.width - dragInitialSelection.width));
            selection.y = std::clamp(
                dragInitialSelection.y + dy,
                0,
                std::max(0, bounds.height - dragInitialSelection.height));
            UpdateToolbarRects();
            InvalidateDisplay(activeDisplayIndex);
            UpdateCursor(activeDisplayIndex, pt);
            return;
        }

        if (isDrawing && activeItem.has_value()) {
            const IntRect clip = ActiveClipBoundsForDisplay(drawingDisplayIndex);
            if (clip.empty()) {
                return;
            }
            const float cx = static_cast<float>(std::clamp(
                static_cast<double>(pt.x),
                static_cast<double>(clip.x),
                static_cast<double>(clip.right())));
            const float cy = static_cast<float>(std::clamp(
                static_cast<double>(pt.y),
                static_cast<double>(clip.y),
                static_cast<double>(clip.bottom())));
            const PointF clamped{cx, cy};
            activeItem->end = clamped;
            if (activeItem->tool == ToolKind::Pen || activeItem->tool == ToolKind::Highlighter) {
                if (activeItem->points.empty()) {
                    activeItem->points.push_back(clamped);
                } else if (activeItem->points.size() < kMaxStrokePoints) {
                    const PointF& prev = activeItem->points.back();
                    const float dx = clamped.x - prev.x;
                    const float dy = clamped.y - prev.y;
                    if ((dx * dx + dy * dy) >= kStrokeDecimationDistSq) {
                        activeItem->points.push_back(clamped);
                    }
                }
            }
            InvalidateDisplay(drawingDisplayIndex);
        }
    }

    void OnMouseUp(size_t displayIndex, NSPoint pt) override {
        if (!isOpen || modalDialogOpen) {
            return;
        }

        if (draggingSv || draggingHue) {
            draggingSv = false;
            draggingHue = false;
            return;
        }

        if (pendingReselect) {
            pendingReselect = false;
            return;
        }

        if (isSelecting) {
            isSelecting = false;
            hasSelection = (selection.width >= kMinSelectionSide && selection.height >= kMinSelectionSide);
            if (!hasSelection) {
                selection = IntRect{};
            }
            UpdateToolbarRects();
            InvalidateAllDisplays();
            UpdateCursor(displayIndex, pt);
            return;
        }

        if (activeResizeHandle >= 0) {
            activeResizeHandle = -1;
            UpdateToolbarRects();
            InvalidateDisplay(activeDisplayIndex);
            UpdateCursor(displayIndex, pt);
            return;
        }

        if (isMovingSelection) {
            isMovingSelection = false;
            UpdateToolbarRects();
            InvalidateDisplay(activeDisplayIndex);
            UpdateCursor(displayIndex, pt);
            return;
        }

        if (isDrawing && activeItem.has_value()) {
            const size_t targetDisp = drawingDisplayIndex;
            isDrawing = false;
            AnnotationItem finished = std::move(*activeItem);
            activeItem.reset();

            if (targetDisp < slots.size()) {
                DisplaySlot& slot = slots[targetDisp];
                const IntRect clip = ActiveClipBoundsForDisplay(targetDisp);

                if (finished.tool == ToolKind::Pixelate) {
                    const IntRect logicalRect = IntRect::FromPoints(
                        static_cast<int>(std::lround(finished.start.x)),
                        static_cast<int>(std::lround(finished.start.y)),
                        static_cast<int>(std::lround(finished.end.x)),
                        static_cast<int>(std::lround(finished.end.y))).Intersect(clip);
                    const IntRect pxRect = LogicalRectToPixelRect(logicalRect, slot.display);
                    if (!logicalRect.empty() && !pxRect.empty() && EnsureWorkingBuffer(slot)) {
                        finished.start = PointF{
                            static_cast<float>(logicalRect.x),
                            static_cast<float>(logicalRect.y)};
                        finished.end = PointF{
                            static_cast<float>(logicalRect.right()),
                            static_cast<float>(logicalRect.bottom())};
                        PixelateFilter::ApplyInPlace(
                            slot.workingBuffer,
                            pxRect,
                            PixelBlockSizeForDisplay(finished.pixelBlockSize, slot.display));
                        (void)RebuildDisplayImage(slot);
                        PushAnnotation(targetDisp, std::move(finished));
                    }
                } else if (finished.tool == ToolKind::Line ||
                           finished.tool == ToolKind::Arrow ||
                           finished.tool == ToolKind::Rectangle) {
                    const float dx = finished.end.x - finished.start.x;
                    const float dy = finished.end.y - finished.start.y;
                    if ((dx * dx + dy * dy) >= 4.0f) {
                        PushAnnotation(targetDisp, std::move(finished));
                    }
                } else {
                    PushAnnotation(targetDisp, std::move(finished));
                }

                InvalidateDisplay(targetDisp);
                InvalidateDisplay(activeDisplayIndex);
            }
            UpdateCursor(displayIndex, pt);
        }
    }

    void OnMouseMoved(size_t displayIndex, NSPoint pt) override {
        if (!isOpen || modalDialogOpen) {
            return;
        }
        UpdateCursor(displayIndex, pt);

        int newV = -1;
        int newH = -1;
        int newPreset = -1;
        if (displayIndex == activeDisplayIndex && (hasSelection || allDisplaysMode) && !isSelecting) {
            const int x = static_cast<int>(std::lround(pt.x));
            const int y = static_cast<int>(std::lround(pt.y));
            newV = HitTestVerticalBar(x, y);
            newH = HitTestHorizontalBar(x, y);
            newPreset = HitTestColorPreset(x, y);
        }
        if (newV != hoverVIndex || newH != hoverHIndex || newPreset != hoverPresetIndex) {
            hoverVIndex = newV;
            hoverHIndex = newH;
            hoverPresetIndex = newPreset;
            InvalidateDisplay(activeDisplayIndex);
        }
    }

    void OnMouseExited(size_t displayIndex) override {
        if (!isOpen || displayIndex != activeDisplayIndex) {
            return;
        }
        if (hoverVIndex != -1 || hoverHIndex != -1 || hoverPresetIndex != -1) {
            hoverVIndex = -1;
            hoverHIndex = -1;
            hoverPresetIndex = -1;
            InvalidateDisplay(activeDisplayIndex);
        }
    }

    void OnRightMouseDown(size_t displayIndex, NSPoint pt) override {
        (void)displayIndex;
        (void)pt;
        if (!isOpen || modalDialogOpen) {
            return;
        }
        if (colorPopoverOpen) {
            colorPopoverOpen = false;
            draggingSv = false;
            draggingHue = false;
            InvalidateDisplay(activeDisplayIndex);
        } else {
            CloseSafely();
        }
    }

    void OnScrollWheel(size_t displayIndex, NSEvent* event) override {
        (void)displayIndex;
        if (!isOpen || modalDialogOpen || !activeTool.has_value() ||
            (!hasSelection && !allDisplaysMode) || colorPopoverOpen || event == nil) {
            return;
        }
        const CGFloat dy = event.scrollingDeltaY;
        if (std::fabs(dy) < 0.01) {
            return;
        }
        const float step = event.hasPreciseScrollingDeltas
            ? std::clamp(static_cast<float>(dy) * 0.15f, -2.0f, 2.0f)
            : ((dy > 0.0) ? 1.0f : -1.0f);

        if (*activeTool == ToolKind::Text) {
            textFontSize = std::clamp(textFontSize + step, 12.0f, 48.0f);
            if (textField != nil) {
                textField.font = [NSFont systemFontOfSize:static_cast<CGFloat>(textFontSize)
                                                   weight:NSFontWeightRegular];
                ResizeInlineTextFieldHeight(textField);
            }
        } else if (*activeTool == ToolKind::Highlighter) {
            highlighterWidth = std::clamp(highlighterWidth + step, 14.0f, 24.0f);
        } else if (*activeTool == ToolKind::Pixelate) {
            const int delta = (step > 0.0f) ? 2 : -2;
            pixelBlockSize = std::clamp(pixelBlockSize + delta, 4, 32);
        } else {
            strokeWidth = std::clamp(strokeWidth + step, 1.0f, 24.0f);
        }
    }

    bool OnKeyEvent(NSEvent* event) override {
        if (!isOpen || modalDialogOpen || event == nil || event.type != NSEventTypeKeyDown) {
            return false;
        }
        const NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
        const bool cmd = (mods & NSEventModifierFlagCommand) != 0u;
        const bool shift = (mods & NSEventModifierFlagShift) != 0u;
        const unsigned short keyCode = event.keyCode;
        NSString* chars = [event.charactersIgnoringModifiers lowercaseString];
        const bool hasAsciiChar =
            (chars != nil && chars.length == 1u &&
             [chars characterAtIndex:0u] >= 0x20u &&
             [chars characterAtIndex:0u] <= 0x7Eu);

        // Prefer charactersIgnoringModifiers on ASCII Latin layouts (AZERTY/Dvorak/QWERTY);
        // fall back to physical ANSI keyCode only when chars is empty or non-ASCII (e.g. Arabic).
        auto matchesKey = [keyCode, chars, hasAsciiChar](unsigned short expectedCode, NSString* expectedChar) -> bool {
            if (hasAsciiChar) {
                return [chars isEqualToString:expectedChar];
            }
            return keyCode == expectedCode;
        };

        // While inline text is open, keep text-editing shortcuts routed to the field editor.
        if (textField != nil) {
            if (keyCode == kKeyCodeEscape) {
                CancelInlineText();
                return true;
            }
            if (cmd && matchesKey(kKeyCodeS, @"s")) {
                ExecuteSave();
                return true;
            }
            NSText* rawEditor = textField.currentEditor;
            if (cmd && [rawEditor isKindOfClass:[NSTextView class]]) {
                NSTextView* editor = static_cast<NSTextView*>(rawEditor);
                if (matchesKey(kKeyCodeC, @"c")) {
                    if (editor.selectedRange.length > 0u) {
                        [editor copy:nil];
                    } else {
                        ExecuteCopy();
                    }
                    return true;
                }
                if (matchesKey(kKeyCodeA, @"a")) {
                    [editor selectAll:nil];
                    return true;
                }
                if (matchesKey(kKeyCodeX, @"x")) {
                    [editor cut:nil];
                    return true;
                }
                if (matchesKey(kKeyCodeV, @"v")) {
                    [editor paste:nil];
                    return true;
                }
                if (matchesKey(kKeyCodeZ, @"z")) {
                    if (editor.undoManager != nil) {
                        if (shift) {
                            [editor.undoManager redo];
                        } else {
                            [editor.undoManager undo];
                        }
                    }
                    return true;
                }
            }
            return false;
        }

        if (keyCode == kKeyCodeEscape) {
            if (colorPopoverOpen) {
                colorPopoverOpen = false;
                draggingSv = false;
                draggingHue = false;
                InvalidateDisplay(activeDisplayIndex);
            } else {
                CloseSafely();
            }
            return true;
        }

        if ((keyCode == kKeyCodeReturn || keyCode == kKeyCodeKeypadEnter) && colorPopoverOpen) {
            colorPopoverOpen = false;
            draggingSv = false;
            draggingHue = false;
            InvalidateDisplay(activeDisplayIndex);
            return true;
        }

        if (cmd) {
            if (matchesKey(kKeyCodeC, @"c")) {
                ExecuteCopy();
                return true;
            }
            if (matchesKey(kKeyCodeS, @"s")) {
                ExecuteSave();
                return true;
            }
            if (matchesKey(kKeyCodeZ, @"z")) {
                if (shift) {
                    ExecuteRedo();
                } else {
                    ExecuteUndo();
                }
                return true;
            }
            if (matchesKey(kKeyCodeY, @"y")) {
                ExecuteRedo();
                return true;
            }
            if (matchesKey(kKeyCodeA, @"a")) {
                CycleFullScreen();
                return true;
            }
        }

        return false;
    }

    void OnInlineTextChanged(NSTextField* changedField) override {
        if (changedField == nil || changedField != textField) {
            return;
        }
        ApplyInlineTextStyling(changedField);
        ResizeInlineTextFieldHeight(changedField);
    }

    bool OnInlineTextCommand(NSTextView* textView, SEL commandSelector) override {
        if (commandSelector == @selector(insertNewline:)) {
            NSEvent* current = [NSApp currentEvent];
            const bool shiftHeld =
                (current != nil) &&
                ((current.modifierFlags & NSEventModifierFlagShift) != 0u);
            if (shiftHeld) {
                if (textView != nil) {
                    [textView insertNewlineIgnoringFieldEditor:nil];
                }
                if (textField != nil) {
                    ResizeInlineTextFieldHeight(textField);
                }
                return true;
            }
            CommitInlineText();
            return true;
        }
        if (commandSelector == @selector(cancelOperation:)) {
            CancelInlineText();
            return true;
        }
        return false;
    }
};

OverlaySessionMac::OverlaySessionMac(
    std::vector<CapturedDisplayMac> displays,
    AppSettings settings,
    bool initialFullScreen,
    std::function<void(const std::string& colorHex)> onColorChanged,
    std::function<void(const std::string& titleUtf8, const std::string& bodyUtf8)> onNotify,
    std::function<void()> onClosed)
    : _impl(std::make_unique<Impl>(
          std::move(displays),
          std::move(settings),
          initialFullScreen,
          std::move(onColorChanged),
          std::move(onNotify),
          std::move(onClosed))) {}

OverlaySessionMac::~OverlaySessionMac() {
    if (_impl) {
        _impl->onClosed = nullptr;
        _impl->CloseSafely();
    }
}

bool OverlaySessionMac::Show() {
    return _impl && _impl->Show();
}

void OverlaySessionMac::CloseSafely() {
    if (_impl) {
        _impl->CloseSafely();
    }
}

bool OverlaySessionMac::IsOpen() const noexcept {
    return _impl && _impl->isOpen;
}

} // namespace swiftshot
