#pragma once

#include "core/Geometry.hpp"

#include <cstdint>
#include <vector>

namespace swiftshot {

// BGRA32 pixel buffer (4 bytes per pixel, top-down rows).
struct PixelBuffer {
    int width = 0;
    int height = 0;
    int stride = 0;
    std::vector<uint8_t> pixels;

    static PixelBuffer Create(int width, int height);
    bool empty() const noexcept { return width <= 0 || height <= 0 || pixels.empty(); }
    PixelBuffer Crop(const IntRect& rect) const;
    bool BlitFrom(const PixelBuffer& patch, int dstX, int dstY) noexcept;
    PixelBuffer DeepCopy() const;
    void Clear() noexcept;
};

class PixelateFilter {
public:
    static void ApplyInPlace(PixelBuffer& buffer, const IntRect& region, int blockSize = 10) noexcept;
};

} // namespace swiftshot
