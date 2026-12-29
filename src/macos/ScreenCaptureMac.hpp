#pragma once

#include "core/Geometry.hpp"
#include "core/Imaging.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace swiftshot {

struct CapturedDisplayMac {
    uint32_t displayId = 0;
    IntRect cgBoundsPoints{};   // Top-left origin in logical points (CG coordinates)
    double appKitFrameX = 0.0;  // Bottom-left origin in logical points (NSScreen.frame)
    double appKitFrameY = 0.0;
    double appKitFrameW = 0.0;
    double appKitFrameH = 0.0;
    double backingScale = 1.0;  // Exact NSScreen.backingScaleFactor (1.0 or 2.0)
    PixelBuffer pixels;         // Top-down BGRA32 at full Retina pixel dims
};

class ScreenCaptureMac {
public:
    static bool HasPermission() noexcept;
    static void ShowPermissionRecoveryAlert(bool isPostUpdateLikely = false);
    static void CaptureAllDisplaysAsync(
        std::function<void(std::vector<CapturedDisplayMac>, bool permissionDenied)> completion);
};

} // namespace swiftshot
