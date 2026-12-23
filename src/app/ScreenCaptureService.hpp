#pragma once

#include "core/Geometry.hpp"
#include "core/Imaging.hpp"

namespace swiftshot {

class ScreenCaptureService {
public:
    static bool CaptureVirtualScreen(IntRect& outBounds, PixelBuffer& outBuffer);
};

} // namespace swiftshot
