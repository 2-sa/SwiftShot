#include "macos/ImageExportMac.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace swiftshot {

namespace {

constexpr int kMaxExportDimension = 16384;
constexpr uint64_t kMaxExportPixels = 100'000'000ULL;

CGBitmapInfo Bgra32PremulBitmapInfo() noexcept {
    return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) |
           static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst);
}

CGColorSpaceRef CreateSRGBColorSpace() noexcept {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (cs == nullptr) {
        cs = CGColorSpaceCreateDeviceRGB();
    }
    return cs;
}

bool IsValidExportDimensions(int width, int height) noexcept {
    if (width <= 0 || height <= 0 ||
        width > kMaxExportDimension || height > kMaxExportDimension) {
        return false;
    }
    const uint64_t pixelCount =
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    return pixelCount <= kMaxExportPixels;
}

void DrawPolylinePath(
    CGContextRef ctx,
    const std::vector<PointF>& points,
    float offsetX,
    float offsetY) noexcept {
    CGContextBeginPath(ctx);
    const CGPoint first = CGPointMake(
        static_cast<CGFloat>(points[0].x - offsetX),
        static_cast<CGFloat>(points[0].y - offsetY));
    CGContextMoveToPoint(ctx, first.x, first.y);
    for (size_t i = 1u; i < points.size(); ++i) {
        CGContextAddLineToPoint(
            ctx,
            static_cast<CGFloat>(points[i].x - offsetX),
            static_cast<CGFloat>(points[i].y - offsetY));
    }
    CGContextStrokePath(ctx);
}

void DrawFilledDot(
    CGContextRef ctx,
    CGPoint center,
    CGFloat radius) noexcept {
    const CGRect ellipseRect = CGRectMake(
        center.x - radius,
        center.y - radius,
        radius * 2.0,
        radius * 2.0);
    CGContextFillEllipseInRect(ctx, ellipseRect);
}

void DrawTextAnnotationCG(
    CGContextRef ctx,
    const AnnotationItem& item,
    float offsetX,
    float offsetY,
    const IntRect& clipBoundsPoints) {
    if (item.text.empty()) {
        return;
    }

    @autoreleasepool {
        const std::string utf8 = WideToUtf8(item.text);
        if (utf8.empty()) {
            return;
        }

        NSString* nsText = [[NSString alloc] initWithBytes:utf8.data()
                                                    length:utf8.size()
                                                  encoding:NSUTF8StringEncoding];
        if (nsText == nil || nsText.length == 0u) {
            return;
        }

        const bool isRtl = ImageExportMac::IsArabicRtlText(item.text);
        const CGFloat fontSize = (item.fontSize > 0.0f)
            ? static_cast<CGFloat>(item.fontSize)
            : 18.0;

        CTFontRef font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, fontSize, nullptr);
        if (font == nullptr) {
            return;
        }

        CTTextAlignment alignment = isRtl ? kCTTextAlignmentRight : kCTTextAlignmentLeft;
        CTWritingDirection writingDir = isRtl
            ? kCTWritingDirectionRightToLeft
            : kCTWritingDirectionLeftToRight;
        CTLineBreakMode lineBreak = kCTLineBreakByWordWrapping;

        CTParagraphStyleSetting styleSettings[3] = {
            {kCTParagraphStyleSpecifierAlignment, sizeof(alignment), &alignment},
            {kCTParagraphStyleSpecifierBaseWritingDirection, sizeof(writingDir), &writingDir},
            {kCTParagraphStyleSpecifierLineBreakMode, sizeof(lineBreak), &lineBreak},
        };
        CTParagraphStyleRef paragraphStyle = CTParagraphStyleCreate(styleSettings, 3u);

        CGColorSpaceRef colorSpace = CreateSRGBColorSpace();
        const CGFloat rgba[4] = {
            static_cast<CGFloat>(item.color.r) / 255.0,
            static_cast<CGFloat>(item.color.g) / 255.0,
            static_cast<CGFloat>(item.color.b) / 255.0,
            static_cast<CGFloat>(item.color.a) / 255.0,
        };
        CGColorRef textColor = (colorSpace != nullptr) ? CGColorCreate(colorSpace, rgba) : nullptr;
        if (colorSpace != nullptr) {
            CGColorSpaceRelease(colorSpace);
        }

        NSMutableDictionary* attrs = [NSMutableDictionary dictionaryWithCapacity:3u];
        attrs[(__bridge NSString*)kCTFontAttributeName] = (__bridge id)font;
        if (textColor != nullptr) {
            attrs[(__bridge NSString*)kCTForegroundColorAttributeName] = (__bridge id)textColor;
        }
        if (paragraphStyle != nullptr) {
            attrs[(__bridge NSString*)kCTParagraphStyleAttributeName] = (__bridge id)paragraphStyle;
        }

        NSAttributedString* attrStr = [[NSAttributedString alloc] initWithString:nsText attributes:attrs];
        CTFramesetterRef framesetter = CTFramesetterCreateWithAttributedString(
            (__bridge CFAttributedStringRef)attrStr);

        if (framesetter != nullptr) {
            const CGFloat localX = static_cast<CGFloat>(item.start.x - offsetX);
            const CGFloat localY = static_cast<CGFloat>(item.start.y - offsetY);
            const bool hasEndWidth = (item.end.x > item.start.x);
            const CGFloat preferredW = hasEndWidth
                ? static_cast<CGFloat>(item.end.x - item.start.x)
                : 220.0;

            CGFloat boxX = localX;
            CGFloat boxW = std::max<CGFloat>(40.0, preferredW);

            if (!clipBoundsPoints.empty()) {
                const CGFloat clipL = static_cast<CGFloat>(clipBoundsPoints.x) - static_cast<CGFloat>(offsetX);
                const CGFloat clipR = static_cast<CGFloat>(clipBoundsPoints.right()) - static_cast<CGFloat>(offsetX);
                if (isRtl) {
                    const CGFloat anchorR = hasEndWidth
                        ? static_cast<CGFloat>(item.end.x - offsetX)
                        : (localX + 220.0);
                    const CGFloat clampedR = std::clamp(
                        anchorR,
                        clipL + 40.0,
                        std::max(clipL + 40.0, clipR));
                    boxX = clipL;
                    boxW = std::max<CGFloat>(40.0, clampedR - clipL);
                } else {
                    const CGFloat availW = std::max<CGFloat>(40.0, clipR - localX);
                    boxX = localX;
                    boxW = availW;
                }
            }

            const CGSize suggested = CTFramesetterSuggestFrameSizeWithConstraints(
                framesetter,
                CFRangeMake(0, 0),
                nullptr,
                CGSizeMake(boxW, 10000.0),
                nullptr);
            const CGFloat minH = std::max<CGFloat>(fontSize * 1.6, 24.0);
            const CGFloat boxH = std::max(minH, std::ceil(suggested.height) + 6.0);
            const CGFloat boxY = localY;

            // `ctx` has a top-left Y-down CTM, whereas CoreText draws with a bottom-left Y-up
            // coordinate frame. Flip locally around the text box so glyphs render right-side-up
            // and top-aligned at (boxX, boxY).
            CGContextSaveGState(ctx);
            CGContextTranslateCTM(ctx, boxX, boxY + boxH);
            CGContextScaleCTM(ctx, 1.0, -1.0);
            CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);

            CGPathRef textPath = CGPathCreateWithRect(CGRectMake(0.0, 0.0, boxW, boxH), nullptr);
            if (textPath != nullptr) {
                CTFrameRef frame = CTFramesetterCreateFrame(framesetter, CFRangeMake(0, 0), textPath, nullptr);
                if (frame != nullptr) {
                    CTFrameDraw(frame, ctx);
                    CFRelease(frame);
                }
                CGPathRelease(textPath);
            }

            CGContextRestoreGState(ctx);
            CFRelease(framesetter);
        }

        if (textColor != nullptr) {
            CGColorRelease(textColor);
        }
        if (paragraphStyle != nullptr) {
            CFRelease(paragraphStyle);
        }
        CFRelease(font);
    }
}

CFDataRef EncodeImageExifFree(CGImageRef image, ImageFormat format) {
    if (image == nullptr) {
        return nullptr;
    }

    @autoreleasepool {
        CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, 0);
        if (data == nullptr) {
            return nullptr;
        }

        NSString* typeId = (format == ImageFormat::Jpg)
            ? UTTypeJPEG.identifier
            : UTTypePNG.identifier;
        CGImageDestinationRef dest = CGImageDestinationCreateWithData(
            data,
            (__bridge CFStringRef)typeId,
            1u,
            nullptr);
        if (dest == nullptr) {
            CFRelease(data);
            return nullptr;
        }

        // Write zero EXIF/TIFF/GPS/XMP metadata dictionaries.
        if (format == ImageFormat::Jpg) {
            NSDictionary* props = @{
                (__bridge NSString*)kCGImageDestinationLossyCompressionQuality: @(0.92),
            };
            CGImageDestinationAddImage(dest, image, (__bridge CFDictionaryRef)props);
        } else {
            CGImageDestinationAddImage(dest, image, nullptr);
        }

        const bool finalized = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        if (!finalized || CFDataGetLength(data) <= 0) {
            CFRelease(data);
            return nullptr;
        }
        return data;
    }
}

} // namespace

bool ImageExportMac::IsArabicRtlText(std::wstring_view text) noexcept {
    for (const wchar_t rawCh : text) {
        const uint32_t ch = static_cast<uint32_t>(rawCh);
        if ((ch >= 0x0600u && ch <= 0x06FFu) ||
            (ch >= 0x0750u && ch <= 0x077Fu) ||
            (ch >= 0x08A0u && ch <= 0x08FFu) ||
            (ch >= 0xFB50u && ch <= 0xFDFFu) ||
            (ch >= 0xFE70u && ch <= 0xFEFFu)) {
            return true;
        }
    }
    return false;
}

void ImageExportMac::DrawAnnotationCG(
    CGContextRef ctx,
    const AnnotationItem& item,
    float offsetX,
    float offsetY,
    const IntRect& clipBoundsPoints) {
    if (ctx == nullptr || item.tool == ToolKind::Pixelate) {
        return;
    }

    CGContextSaveGState(ctx);
    if (!clipBoundsPoints.empty()) {
        CGContextClipToRect(
            ctx,
            CGRectMake(
                static_cast<CGFloat>(clipBoundsPoints.x) - static_cast<CGFloat>(offsetX),
                static_cast<CGFloat>(clipBoundsPoints.y) - static_cast<CGFloat>(offsetY),
                static_cast<CGFloat>(clipBoundsPoints.width),
                static_cast<CGFloat>(clipBoundsPoints.height)));
    }

    const CGFloat r = static_cast<CGFloat>(item.color.r) / 255.0;
    const CGFloat g = static_cast<CGFloat>(item.color.g) / 255.0;
    const CGFloat b = static_cast<CGFloat>(item.color.b) / 255.0;
    const CGFloat a = static_cast<CGFloat>(item.color.a) / 255.0;
    const CGFloat strokeW = (item.strokeWidth > 0.0f)
        ? static_cast<CGFloat>(item.strokeWidth)
        : 3.0;

    auto pt = [offsetX, offsetY](PointF p) noexcept {
        return CGPointMake(
            static_cast<CGFloat>(p.x - offsetX),
            static_cast<CGFloat>(p.y - offsetY));
    };

    switch (item.tool) {
        case ToolKind::Pen: {
            if (item.points.empty()) {
                break;
            }
            CGContextSetRGBStrokeColor(ctx, r, g, b, a);
            CGContextSetRGBFillColor(ctx, r, g, b, a);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextSetLineJoin(ctx, kCGLineJoinRound);
            CGContextSetLineWidth(ctx, strokeW);
            if (item.points.size() == 1u) {
                DrawFilledDot(ctx, pt(item.points[0]), strokeW * 0.5);
            } else {
                DrawPolylinePath(ctx, item.points, offsetX, offsetY);
            }
            break;
        }
        case ToolKind::Highlighter: {
            if (item.points.empty()) {
                break;
            }
            const CGFloat hlWidth = std::max<CGFloat>(14.0, static_cast<CGFloat>(item.strokeWidth));
            const CGFloat hlAlpha = a * 0.38;
            CGContextSetRGBStrokeColor(ctx, r, g, b, hlAlpha);
            CGContextSetRGBFillColor(ctx, r, g, b, hlAlpha);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextSetLineJoin(ctx, kCGLineJoinRound);
            CGContextSetLineWidth(ctx, hlWidth);
            if (item.points.size() == 1u) {
                DrawFilledDot(ctx, pt(item.points[0]), hlWidth * 0.5);
            } else {
                DrawPolylinePath(ctx, item.points, offsetX, offsetY);
            }
            break;
        }
        case ToolKind::Line: {
            const CGPoint p1 = pt(item.start);
            const CGPoint p2 = pt(item.end);
            CGContextSetRGBStrokeColor(ctx, r, g, b, a);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextSetLineWidth(ctx, strokeW);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, p1.x, p1.y);
            CGContextAddLineToPoint(ctx, p2.x, p2.y);
            CGContextStrokePath(ctx);
            break;
        }
        case ToolKind::Arrow: {
            const CGPoint p1 = pt(item.start);
            const CGPoint p2 = pt(item.end);
            const CGFloat dx = p2.x - p1.x;
            const CGFloat dy = p2.y - p1.y;
            const CGFloat distSq = dx * dx + dy * dy;

            CGContextSetRGBStrokeColor(ctx, r, g, b, a);
            CGContextSetRGBFillColor(ctx, r, g, b, a);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextSetLineJoin(ctx, kCGLineJoinRound);
            CGContextSetLineWidth(ctx, strokeW);

            if (distSq < 4.0) {
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, p1.x, p1.y);
                CGContextAddLineToPoint(ctx, p2.x, p2.y);
                CGContextStrokePath(ctx);
                break;
            }

            const CGFloat len = std::sqrt(distSq);
            const CGFloat angle = std::atan2(dy, dx);
            const CGFloat headLen = std::min(std::max<CGFloat>(12.0, strokeW * 4.0), len);
            constexpr CGFloat kHalfAngle = 0.45; // ~26 degrees

            const CGFloat shaftBack = headLen * std::cos(kHalfAngle) * 0.85;
            if (len > shaftBack) {
                const CGPoint shaftEnd = CGPointMake(
                    p2.x - shaftBack * std::cos(angle),
                    p2.y - shaftBack * std::sin(angle));
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, p1.x, p1.y);
                CGContextAddLineToPoint(ctx, shaftEnd.x, shaftEnd.y);
                CGContextStrokePath(ctx);
            }

            const CGPoint wing1 = CGPointMake(
                p2.x - headLen * std::cos(angle - kHalfAngle),
                p2.y - headLen * std::sin(angle - kHalfAngle));
            const CGPoint wing2 = CGPointMake(
                p2.x - headLen * std::cos(angle + kHalfAngle),
                p2.y - headLen * std::sin(angle + kHalfAngle));

            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, p2.x, p2.y);
            CGContextAddLineToPoint(ctx, wing1.x, wing1.y);
            CGContextAddLineToPoint(ctx, wing2.x, wing2.y);
            CGContextClosePath(ctx);
            CGContextFillPath(ctx);
            break;
        }
        case ToolKind::Rectangle: {
            const CGPoint p1 = pt(item.start);
            const CGPoint p2 = pt(item.end);
            const CGRect rect = CGRectMake(
                std::min(p1.x, p2.x),
                std::min(p1.y, p2.y),
                std::fabs(p2.x - p1.x),
                std::fabs(p2.y - p1.y));
            CGContextSetRGBStrokeColor(ctx, r, g, b, a);
            CGContextSetLineJoin(ctx, kCGLineJoinMiter);
            CGContextSetLineWidth(ctx, strokeW);
            CGContextStrokeRect(ctx, rect);
            break;
        }
        case ToolKind::Text: {
            DrawTextAnnotationCG(ctx, item, offsetX, offsetY, clipBoundsPoints);
            break;
        }
        case ToolKind::Pixelate:
            break;
    }

    CGContextRestoreGState(ctx);
}

CGImageRef ImageExportMac::CreateCGImageFromPixelBuffer(const PixelBuffer& buf) {
    if (buf.empty() || buf.width <= 0 || buf.height <= 0 || buf.stride < buf.width * 4) {
        return nullptr;
    }
    if (buf.width > 32768 || buf.height > 32768) {
        return nullptr;
    }

    const uint64_t byteCount64 =
        static_cast<uint64_t>(buf.stride) * static_cast<uint64_t>(buf.height);
    if (byteCount64 == 0u ||
        byteCount64 > buf.pixels.size() ||
        byteCount64 > static_cast<uint64_t>(std::numeric_limits<CFIndex>::max())) {
        return nullptr;
    }

    // Copy into an owned CFDataRef so the returned CGImageRef remains safe even after
    // the caller mutates or clears `buf`.
    CFDataRef data = CFDataCreate(
        kCFAllocatorDefault,
        buf.pixels.data(),
        static_cast<CFIndex>(byteCount64));
    if (data == nullptr) {
        return nullptr;
    }

    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CFRelease(data);
    if (provider == nullptr) {
        return nullptr;
    }

    CGColorSpaceRef colorSpace = CreateSRGBColorSpace();
    if (colorSpace == nullptr) {
        CGDataProviderRelease(provider);
        return nullptr;
    }

    CGImageRef image = CGImageCreate(
        static_cast<size_t>(buf.width),
        static_cast<size_t>(buf.height),
        8u,
        32u,
        static_cast<size_t>(buf.stride),
        colorSpace,
        Bgra32PremulBitmapInfo(),
        provider,
        nullptr,
        false,
        kCGRenderingIntentDefault);

    CGColorSpaceRelease(colorSpace);
    CGDataProviderRelease(provider);
    return image;
}

CGImageRef ImageExportMac::ComposeSingleDisplay(
    const CapturedDisplayMac& display,
    const PixelBuffer& activePixels,
    const IntRect& selectionPoints,
    const std::vector<AnnotationItem>& annotations) {
    if (activePixels.empty() || selectionPoints.empty()) {
        return nullptr;
    }

    const double scale = (display.backingScale >= 1.0) ? display.backingScale : 1.0;
    const int dispW = (display.cgBoundsPoints.width > 0)
        ? display.cgBoundsPoints.width
        : std::max(1, static_cast<int>(std::lround(static_cast<double>(activePixels.width) / scale)));
    const int dispH = (display.cgBoundsPoints.height > 0)
        ? display.cgBoundsPoints.height
        : std::max(1, static_cast<int>(std::lround(static_cast<double>(activePixels.height) / scale)));

    const IntRect displayLocalBounds{0, 0, dispW, dispH};
    const IntRect clippedPts = selectionPoints.Intersect(displayLocalBounds);
    if (clippedPts.empty()) {
        return nullptr;
    }

    const int pxX = static_cast<int>(std::lround(static_cast<double>(clippedPts.x) * scale));
    const int pxY = static_cast<int>(std::lround(static_cast<double>(clippedPts.y) * scale));
    const int pxR = static_cast<int>(std::lround(static_cast<double>(clippedPts.right()) * scale));
    const int pxB = static_cast<int>(std::lround(static_cast<double>(clippedPts.bottom()) * scale));
    const IntRect pxRect = IntRect::FromPoints(pxX, pxY, pxR, pxB)
        .Intersect(IntRect{0, 0, activePixels.width, activePixels.height});
    if (!IsValidExportDimensions(pxRect.width, pxRect.height)) {
        return nullptr;
    }

    const PixelBuffer cropped = activePixels.Crop(pxRect);
    if (cropped.empty() || !IsValidExportDimensions(cropped.width, cropped.height)) {
        return nullptr;
    }

    CGColorSpaceRef colorSpace = CreateSRGBColorSpace();
    if (colorSpace == nullptr) {
        return nullptr;
    }

    // Let Quartz allocate and own the bitmap storage so CGBitmapContextCreateImage never
    // references a stack-owned std::vector after this function returns.
    CGContextRef ctx = CGBitmapContextCreate(
        nullptr,
        static_cast<size_t>(cropped.width),
        static_cast<size_t>(cropped.height),
        8u,
        0u,
        colorSpace,
        Bgra32PremulBitmapInfo());
    CGColorSpaceRelease(colorSpace);
    if (ctx == nullptr) {
        return nullptr;
    }

    auto* dstData = static_cast<uint8_t*>(CGBitmapContextGetData(ctx));
    const size_t dstStride = CGBitmapContextGetBytesPerRow(ctx);
    const size_t copyBytes = std::min(static_cast<size_t>(cropped.stride), dstStride);
    if (dstData == nullptr || copyBytes < static_cast<size_t>(cropped.width) * 4u) {
        CGContextRelease(ctx);
        return nullptr;
    }

    for (int row = 0; row < cropped.height; ++row) {
        const uint8_t* srcRow =
            cropped.pixels.data() + static_cast<size_t>(row) * static_cast<size_t>(cropped.stride);
        uint8_t* dstRow = dstData + static_cast<size_t>(row) * dstStride;
        std::memcpy(dstRow, srcRow, copyBytes);
    }

    // Flip CTM to top-left origin in logical points scaled to full Retina pixel dimensions.
    const CGFloat effScaleX = static_cast<CGFloat>(cropped.width) / static_cast<CGFloat>(clippedPts.width);
    const CGFloat effScaleY = static_cast<CGFloat>(cropped.height) / static_cast<CGFloat>(clippedPts.height);
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, 0.0, static_cast<CGFloat>(cropped.height));
    CGContextScaleCTM(ctx, effScaleX, -effScaleY);

    for (const auto& item : annotations) {
        if (item.tool == ToolKind::Pixelate) {
            continue;
        }
        DrawAnnotationCG(
            ctx,
            item,
            static_cast<float>(clippedPts.x),
            static_cast<float>(clippedPts.y),
            clippedPts);
    }

    CGContextRestoreGState(ctx);
    CGContextFlush(ctx);

    CGImageRef outImage = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return outImage;
}

CGImageRef ImageExportMac::ComposeAllDisplays(
    const std::vector<CapturedDisplayMac>& displays,
    const std::vector<const PixelBuffer*>& activeBuffers,
    const std::vector<std::vector<AnnotationItem>>& perDisplayAnnotations,
    bool opaqueBackground) {
    if (displays.empty() || activeBuffers.size() != displays.size()) {
        return nullptr;
    }

    bool anyValid = false;
    int64_t minX = 0;
    int64_t minY = 0;
    int64_t maxR = 0;
    int64_t maxB = 0;
    double maxScale = 1.0;

    for (size_t i = 0u; i < displays.size(); ++i) {
        const CapturedDisplayMac& disp = displays[i];
        const PixelBuffer* buf = activeBuffers[i];
        if (buf == nullptr || buf->empty() || disp.cgBoundsPoints.empty()) {
            continue;
        }
        const int64_t x = static_cast<int64_t>(disp.cgBoundsPoints.x);
        const int64_t y = static_cast<int64_t>(disp.cgBoundsPoints.y);
        const int64_t r = x + static_cast<int64_t>(disp.cgBoundsPoints.width);
        const int64_t b = y + static_cast<int64_t>(disp.cgBoundsPoints.height);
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
        const double scale = (disp.backingScale >= 1.0) ? disp.backingScale : 1.0;
        maxScale = std::max(maxScale, scale);
    }

    if (!anyValid) {
        return nullptr;
    }

    const int64_t unionW = maxR - minX;
    const int64_t unionH = maxB - minY;
    if (unionW <= 0 || unionH <= 0) {
        return nullptr;
    }

    const long canvasWL = std::lround(static_cast<double>(unionW) * maxScale);
    const long canvasHL = std::lround(static_cast<double>(unionH) * maxScale);
    if (canvasWL > static_cast<long>(std::numeric_limits<int>::max()) ||
        canvasHL > static_cast<long>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    const int canvasW = static_cast<int>(canvasWL);
    const int canvasH = static_cast<int>(canvasHL);
    if (!IsValidExportDimensions(canvasW, canvasH)) {
        return nullptr;
    }

    CGColorSpaceRef colorSpace = CreateSRGBColorSpace();
    if (colorSpace == nullptr) {
        return nullptr;
    }

    CGContextRef ctx = CGBitmapContextCreate(
        nullptr,
        static_cast<size_t>(canvasW),
        static_cast<size_t>(canvasH),
        8u,
        0u,
        colorSpace,
        Bgra32PremulBitmapInfo());
    CGColorSpaceRelease(colorSpace);
    if (ctx == nullptr) {
        return nullptr;
    }

    const CGRect fullRect = CGRectMake(
        0.0,
        0.0,
        static_cast<CGFloat>(canvasW),
        static_cast<CGFloat>(canvasH));
    if (opaqueBackground) {
        CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 1.0);
        CGContextFillRect(ctx, fullRect);
    } else {
        CGContextClearRect(ctx, fullRect);
    }

    const CGFloat scaleF = static_cast<CGFloat>(maxScale);
    const CGFloat canvasHF = static_cast<CGFloat>(canvasH);

    for (size_t i = 0u; i < displays.size(); ++i) {
        const CapturedDisplayMac& disp = displays[i];
        const PixelBuffer* buf = activeBuffers[i];
        if (buf == nullptr || buf->empty() || disp.cgBoundsPoints.empty()) {
            continue;
        }

        const CGFloat relX = static_cast<CGFloat>(static_cast<int64_t>(disp.cgBoundsPoints.x) - minX);
        const CGFloat relYTop = static_cast<CGFloat>(static_cast<int64_t>(disp.cgBoundsPoints.y) - minY);
        const CGFloat dW = static_cast<CGFloat>(disp.cgBoundsPoints.width);
        const CGFloat dH = static_cast<CGFloat>(disp.cgBoundsPoints.height);

        const CGFloat dstX = relX * scaleF;
        const CGFloat dstY = canvasHF - (relYTop + dH) * scaleF;
        const CGFloat dstW = dW * scaleF;
        const CGFloat dstH = dH * scaleF;

        CGImageRef dispImg = CreateCGImageFromPixelBuffer(*buf);
        if (dispImg != nullptr) {
            CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
            CGContextDrawImage(ctx, CGRectMake(dstX, dstY, dstW, dstH), dispImg);
            CGImageRelease(dispImg);
        }

        if (i < perDisplayAnnotations.size() && !perDisplayAnnotations[i].empty()) {
            CGContextSaveGState(ctx);
            CGContextTranslateCTM(ctx, relX * scaleF, canvasHF - relYTop * scaleF);
            CGContextScaleCTM(ctx, scaleF, -scaleF);

            const IntRect dispClip{0, 0, disp.cgBoundsPoints.width, disp.cgBoundsPoints.height};
            for (const auto& item : perDisplayAnnotations[i]) {
                if (item.tool == ToolKind::Pixelate) {
                    continue;
                }
                DrawAnnotationCG(ctx, item, 0.0f, 0.0f, dispClip);
            }
            CGContextRestoreGState(ctx);
        }
    }

    CGContextFlush(ctx);
    CGImageRef outImage = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return outImage;
}

bool ImageExportMac::CopyImageToClipboard(CGImageRef image) {
    if (image == nullptr) {
        return false;
    }

    @autoreleasepool {
        CFDataRef pngData = EncodeImageExifFree(image, ImageFormat::Png);
        if (pngData == nullptr) {
            return false;
        }
        NSData* nsData = CFBridgingRelease(pngData);
        if (nsData == nil || nsData.length == 0u) {
            return false;
        }

        NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
        if (pasteboard == nil) {
            return false;
        }
        [pasteboard clearContents];
        return [pasteboard setData:nsData forType:NSPasteboardTypePNG] == YES;
    }
}

bool ImageExportMac::SaveImageAtomic(
    CGImageRef image,
    const std::filesystem::path& filePath,
    ImageFormat format) {
    if (image == nullptr || filePath.empty()) {
        return false;
    }

    CFDataRef encoded = EncodeImageExifFree(image, format);
    if (encoded == nullptr) {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path parent = filePath.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            CFRelease(encoded);
            return false;
        }
    }

    std::filesystem::path tmpPath = filePath;
    tmpPath += ".tmp";

    bool wroteOk = false;
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            const auto* bytes = reinterpret_cast<const char*>(CFDataGetBytePtr(encoded));
            const std::streamsize length = static_cast<std::streamsize>(CFDataGetLength(encoded));
            out.write(bytes, length);
            out.flush();
            const bool flushed = out.good();
            out.close();
            wroteOk = flushed && !out.fail();
        }
    }
    CFRelease(encoded);

    if (!wroteOk) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    if (::rename(tmpPath.c_str(), filePath.c_str()) != 0) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    return true;
}

} // namespace swiftshot
