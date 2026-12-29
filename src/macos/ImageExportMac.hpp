#pragma once

#include "core/Annotations.hpp"
#include "core/Geometry.hpp"
#include "core/Imaging.hpp"
#include "core/Settings.hpp"
#include "macos/ScreenCaptureMac.hpp"

#include <CoreGraphics/CoreGraphics.h>

#include <filesystem>
#include <string_view>
#include <vector>

namespace swiftshot {

class ImageExportMac {
public:
    // Draws one non-Pixelate annotation into `ctx`, which MUST already have
    // a flipped top-left origin in logical points (with any backing-scale CTM
    // already applied by the caller).
    static void DrawAnnotationCG(
        CGContextRef ctx,
        const AnnotationItem& item,
        float offsetX,
        float offsetY,
        const IntRect& clipBoundsPoints);

    static bool IsArabicRtlText(std::wstring_view text) noexcept;

    // Creates a retained CGImageRef from top-down BGRA32 PixelBuffer (caller calls CGImageRelease).
    static CGImageRef CreateCGImageFromPixelBuffer(const PixelBuffer& buf);

    // Composes cropped single-display selection at full Retina pixel resolution.
    // Caller calls CGImageRelease on non-null return.
    static CGImageRef ComposeSingleDisplay(
        const CapturedDisplayMac& display,
        const PixelBuffer& activePixels,
        const IntRect& selectionPoints,
        const std::vector<AnnotationItem>& annotations);

    // Composes all displays stitched at max(backingScale).
    // Non-rectangular gaps between misaligned displays are transparent (alpha=0)
    // when opaqueBackground == false (PNG/clipboard) and solid black when true (JPG).
    // Caller calls CGImageRelease on non-null return.
    static CGImageRef ComposeAllDisplays(
        const std::vector<CapturedDisplayMac>& displays,
        const std::vector<const PixelBuffer*>& activeBuffers,
        const std::vector<std::vector<AnnotationItem>>& perDisplayAnnotations,
        bool opaqueBackground);

    // Copies EXIF-free lossless PNG to NSPasteboard.
    static bool CopyImageToClipboard(CGImageRef image);

    // Saves EXIF-free PNG or JPG (quality 0.92) atomically (.tmp + rename).
    static bool SaveImageAtomic(
        CGImageRef image,
        const std::filesystem::path& filePath,
        ImageFormat format);
};

} // namespace swiftshot
