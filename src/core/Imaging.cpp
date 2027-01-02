#include "core/Imaging.hpp"

#include <algorithm>
#include <cstring>

namespace swiftshot {

PixelBuffer PixelBuffer::Create(int w, int h) {
    PixelBuffer out;
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) {
        return out;
    }
    const uint64_t pixelCount = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
    if (pixelCount > 100'000'000ULL) {
        return out;
    }
    const int stride = w * 4;
    try {
        out.pixels.assign(static_cast<size_t>(stride) * static_cast<size_t>(h), 0);
    } catch (...) {
        return PixelBuffer{};
    }
    out.width = w;
    out.height = h;
    out.stride = stride;
    return out;
}

PixelBuffer PixelBuffer::Crop(const IntRect& rect) const {
    if (empty()) {
        return PixelBuffer{};
    }
    const IntRect bounds{0, 0, width, height};
    const IntRect clipped = rect.Intersect(bounds);
    if (clipped.empty()) {
        return PixelBuffer{};
    }

    PixelBuffer out = PixelBuffer::Create(clipped.width, clipped.height);
    if (out.empty()) {
        return out;
    }
    const size_t rowBytes = static_cast<size_t>(clipped.width) * 4;
    for (int row = 0; row < clipped.height; ++row) {
        const uint8_t* src = pixels.data()
            + static_cast<size_t>(clipped.y + row) * static_cast<size_t>(stride)
            + static_cast<size_t>(clipped.x) * 4;
        uint8_t* dst = out.pixels.data() + static_cast<size_t>(row) * static_cast<size_t>(out.stride);
        std::memcpy(dst, src, rowBytes);
    }
    return out;
}

bool PixelBuffer::BlitFrom(const PixelBuffer& patch, int dstX, int dstY) noexcept {
    if (empty() || patch.empty()) {
        return false;
    }
    const IntRect dstBounds{0, 0, width, height};
    const IntRect srcInDst{dstX, dstY, patch.width, patch.height};
    const IntRect clipped = srcInDst.Intersect(dstBounds);
    if (clipped.empty()) {
        return false;
    }

    const int srcStartX = clipped.x - dstX;
    const int srcStartY = clipped.y - dstY;
    const size_t rowBytes = static_cast<size_t>(clipped.width) * 4;
    for (int row = 0; row < clipped.height; ++row) {
        const uint8_t* src = patch.pixels.data()
            + static_cast<size_t>(srcStartY + row) * static_cast<size_t>(patch.stride)
            + static_cast<size_t>(srcStartX) * 4;
        uint8_t* dst = pixels.data()
            + static_cast<size_t>(clipped.y + row) * static_cast<size_t>(stride)
            + static_cast<size_t>(clipped.x) * 4;
        std::memcpy(dst, src, rowBytes);
    }
    return true;
}

PixelBuffer PixelBuffer::DeepCopy() const {
    PixelBuffer out;
    if (empty()) {
        return out;
    }
    try {
        out.pixels = pixels;
    } catch (...) {
        return PixelBuffer{};
    }
    out.width = width;
    out.height = height;
    out.stride = stride;
    return out;
}

void PixelBuffer::Clear() noexcept {
    width = 0;
    height = 0;
    stride = 0;
    std::vector<uint8_t>().swap(pixels);
}

void PixelateFilter::ApplyInPlace(PixelBuffer& buffer, const IntRect& region, int blockSize) noexcept {
    if (buffer.empty() || region.empty()) {
        return;
    }
    const int block = std::max(2, blockSize);
    const IntRect bounds{0, 0, buffer.width, buffer.height};
    const IntRect clipped = region.Intersect(bounds);
    if (clipped.empty()) {
        return;
    }

    for (int by = clipped.y; by < clipped.bottom(); by += block) {
        const int yEnd = std::min(by + block, clipped.bottom());
        for (int bx = clipped.x; bx < clipped.right(); bx += block) {
            const int xEnd = std::min(bx + block, clipped.right());

            uint64_t sumB = 0;
            uint64_t sumG = 0;
            uint64_t sumR = 0;
            uint64_t count = 0;

            for (int y = by; y < yEnd; ++y) {
                const uint8_t* row = buffer.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(buffer.stride);
                for (int x = bx; x < xEnd; ++x) {
                    const uint8_t* px = row + static_cast<size_t>(x) * 4;
                    sumB += px[0];
                    sumG += px[1];
                    sumR += px[2];
                    ++count;
                }
            }

            if (count == 0) {
                continue;
            }
            const uint8_t avgB = static_cast<uint8_t>(sumB / count);
            const uint8_t avgG = static_cast<uint8_t>(sumG / count);
            const uint8_t avgR = static_cast<uint8_t>(sumR / count);

            for (int y = by; y < yEnd; ++y) {
                uint8_t* row = buffer.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(buffer.stride);
                for (int x = bx; x < xEnd; ++x) {
                    uint8_t* px = row + static_cast<size_t>(x) * 4;
                    px[0] = avgB;
                    px[1] = avgG;
                    px[2] = avgR;
                    px[3] = 0xFF;
                }
            }
        }
    }
}

} // namespace swiftshot
