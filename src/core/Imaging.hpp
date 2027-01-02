#pragma once

#include "core/Geometry.hpp"

#include <cstdint>
#include <vector>

namespace swiftshot {

// Non-owning read-only view into a BGRA32 pixel buffer (4 bytes per pixel, top-down rows).
struct PixelBufferView {
    const uint8_t* data = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;

    bool empty() const noexcept {
        return data == nullptr || width <= 0 || height <= 0
            || static_cast<int64_t>(stride) < static_cast<int64_t>(width) * 4;
    }
};

// BGRA32 pixel buffer (4 bytes per pixel, top-down rows).
struct PixelBuffer {
    int width = 0;
    int height = 0;
    int stride = 0;
    std::vector<uint8_t> pixels;

    static PixelBuffer Create(int width, int height);
    bool empty() const noexcept { return width <= 0 || height <= 0 || pixels.empty(); }
    PixelBufferView View() const noexcept;
    PixelBufferView SubView(const IntRect& rect) const noexcept;
    PixelBuffer Crop(const IntRect& rect) const;
    PixelBuffer DeepCopy() const;
    void Clear() noexcept;
};

class PixelateFilter {
public:
    static void ApplyInPlace(PixelBuffer& buffer, const IntRect& region, int blockSize = 10) noexcept;
};

} // namespace swiftshot
