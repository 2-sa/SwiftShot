#define SWIFTSHOT_TEST_MAIN
#include "TestRunner.hpp"

#include "core/Geometry.hpp"
#include "core/Imaging.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstdint>
#include <iomanip>
#include <iostream>

using swiftshot::IntRect;
using swiftshot::PixelBuffer;
using swiftshot::PixelateFilter;
using swiftshot::ScreenCoordinateMapper;

namespace {

void FillDeterministicPattern(PixelBuffer& buf, uint32_t seed) {
    uint32_t state = seed;
    for (size_t i = 0; i < buf.pixels.size(); i += 4) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        buf.pixels[i + 0] = static_cast<uint8_t>(state & 0xFFu);
        buf.pixels[i + 1] = static_cast<uint8_t>((state >> 8) & 0xFFu);
        buf.pixels[i + 2] = static_cast<uint8_t>((state >> 16) & 0xFFu);
        buf.pixels[i + 3] = static_cast<uint8_t>((state >> 24) & 0xFFu);
    }
}

void NaivePixelateReference(PixelBuffer& buffer, const IntRect& region, int blockSize) {
    if (buffer.empty() || region.empty()) {
        return;
    }
    const IntRect bounds{0, 0, buffer.width, buffer.height};
    const IntRect clipped = region.Intersect(bounds);
    if (clipped.empty()) {
        return;
    }
    const int maxDim = std::max(clipped.width, clipped.height);
    const int block = std::min(std::max(2, blockSize), maxDim);

    for (int by = clipped.y; by < clipped.bottom();) {
        const int yEnd = by + std::min(block, clipped.bottom() - by);
        for (int bx = clipped.x; bx < clipped.right();) {
            const int xEnd = bx + std::min(block, clipped.right() - bx);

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
            bx = xEnd;
        }
        by = yEnd;
    }
}

void AssertPixelateMatchesReference(int width, int height, const IntRect& region, int blockSize, uint32_t seed) {
    PixelBuffer actual = PixelBuffer::Create(width, height);
    ASSERT_FALSE(actual.empty());
    FillDeterministicPattern(actual, seed);
    PixelBuffer expected = actual.DeepCopy();

    PixelateFilter::ApplyInPlace(actual, region, blockSize);
    NaivePixelateReference(expected, region, blockSize);

    ASSERT_EQ(actual.pixels.size(), expected.pixels.size());
    ASSERT_TRUE(actual.pixels == expected.pixels);
}

} // namespace

SWIFTSHOT_TEST(FromPoints_NormalizesInvertedCoordinates) {
    const IntRect r = IntRect::FromPoints(200, 150, 10, 20);
    ASSERT_EQ(r.x, 10);
    ASSERT_EQ(r.y, 20);
    ASSERT_EQ(r.width, 190);
    ASSERT_EQ(r.height, 130);
    ASSERT_EQ(r.right(), 200);
    ASSERT_EQ(r.bottom(), 150);
}

SWIFTSHOT_TEST(SelectionToBufferRect_HandlesNegativeMultiMonitorBounds) {
    const IntRect virtualBounds{-1920, -100, 3840, 1180};
    const IntRect selection{-1000, -50, 400, 300};
    const IntRect mapped = ScreenCoordinateMapper::SelectionToBufferRect(selection, virtualBounds);
    ASSERT_EQ(mapped.x, 920);
    ASSERT_EQ(mapped.y, 50);
    ASSERT_EQ(mapped.width, 400);
    ASSERT_EQ(mapped.height, 300);
}

SWIFTSHOT_TEST(SelectionToBufferRect_ClipsOutOfBoundsSelection) {
    const IntRect virtualBounds{-1920, 0, 3840, 1080};
    const IntRect selection{-2000, -20, 200, 120};
    const IntRect mapped = ScreenCoordinateMapper::SelectionToBufferRect(selection, virtualBounds);
    ASSERT_EQ(mapped.x, 0);
    ASSERT_EQ(mapped.y, 0);
    ASSERT_EQ(mapped.width, 120);
    ASSERT_EQ(mapped.height, 100);
}

SWIFTSHOT_TEST(SelectionToBufferRect_EmptyWhenCompletelyOutside) {
    const IntRect virtualBounds{0, 0, 1920, 1080};
    const IntRect selection{2000, 500, 100, 100};
    const IntRect mapped = ScreenCoordinateMapper::SelectionToBufferRect(selection, virtualBounds);
    ASSERT_TRUE(mapped.empty());
}

SWIFTSHOT_TEST(PixelBuffer_CropAndDeepCopyAreIndependent) {
    PixelBuffer src = PixelBuffer::Create(4, 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            uint8_t* px = src.pixels.data() + static_cast<size_t>(y) * src.stride + static_cast<size_t>(x) * 4;
            px[0] = static_cast<uint8_t>(x * 10);
            px[1] = static_cast<uint8_t>(y * 20);
            px[2] = 0xAA;
            px[3] = 0xFF;
        }
    }

    PixelBuffer copy = src.DeepCopy();
    copy.pixels[0] = 0x55;
    ASSERT_EQ(src.pixels[0], static_cast<uint8_t>(0));

    PixelBuffer crop = src.Crop(IntRect{1, 2, 2, 2});
    ASSERT_EQ(crop.width, 2);
    ASSERT_EQ(crop.height, 2);
    ASSERT_EQ(crop.pixels[0], static_cast<uint8_t>(10));
    ASSERT_EQ(crop.pixels[1], static_cast<uint8_t>(40));
    ASSERT_EQ(crop.pixels[2], static_cast<uint8_t>(0xAA));
    ASSERT_EQ(crop.pixels[3], static_cast<uint8_t>(0xFF));
}

SWIFTSHOT_TEST(PixelateFilter_AveragesRegionAndPreservesOutside) {
    PixelBuffer buf = PixelBuffer::Create(4, 4);
    // Top-left 2x2: half black, half white (expected average 127).
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            uint8_t* px = buf.pixels.data() + static_cast<size_t>(y) * buf.stride + static_cast<size_t>(x) * 4;
            const uint8_t v = (x == 0) ? 0 : 254;
            px[0] = v;
            px[1] = v;
            px[2] = v;
            px[3] = 0xFF;
        }
    }
    // Outside pixel at (3, 3): distinct sentinel.
    uint8_t* outside = buf.pixels.data() + 3 * buf.stride + 3 * 4;
    outside[0] = 11;
    outside[1] = 22;
    outside[2] = 33;
    outside[3] = 0xFF;

    PixelateFilter::ApplyInPlace(buf, IntRect{-5, -5, 7, 7}, 2);
    ASSERT_EQ(buf.pixels[0], static_cast<uint8_t>(127));
    ASSERT_EQ(buf.pixels[1], static_cast<uint8_t>(127));
    ASSERT_EQ(buf.pixels[2], static_cast<uint8_t>(127));
    ASSERT_EQ(buf.pixels[3], static_cast<uint8_t>(0xFF));
    ASSERT_EQ(outside[0], static_cast<uint8_t>(11));
    ASSERT_EQ(outside[1], static_cast<uint8_t>(22));
    ASSERT_EQ(outside[2], static_cast<uint8_t>(33));
}

SWIFTSHOT_TEST(PixelateFilter_BitExactAcrossBlockSizesAndOddDimensions) {
    constexpr std::array<int, 9> kBlockSizes = {1, 2, 4, 10, 17, 64, 65, 5000, INT_MAX};
    const std::array<IntRect, 4> regions = {
        IntRect{0, 0, 137, 91},        // full odd-sized buffer
        IntRect{13, 19, 89, 53},       // interior odd-aligned sub-rect
        IntRect{-25, -17, 100, 70},    // negative-origin clipped region
        IntRect{90, 50, 200, 200},     // bottom-right overflowing region
    };

    uint32_t seed = 0x13579BDFu;
    for (int blockSize : kBlockSizes) {
        for (const IntRect& region : regions) {
            AssertPixelateMatchesReference(137, 91, region, blockSize, seed);
            seed += 0x9E3779B9u;
        }
    }
}

SWIFTSHOT_TEST(PixelateFilter_BitExactAcrossChunkBoundaryAndLargeWidth) {
    // Exceeds 256-block horizontal chunk width:
    // 513px / 2 = 256 full blocks + 1px partial tail
    AssertPixelateMatchesReference(513, 5, IntRect{0, 0, 513, 5}, 2, 0x2468ACE1u);
    // 600px / 2 = 300 blocks across 2 chunks
    AssertPixelateMatchesReference(600, 17, IntRect{3, 2, 595, 13}, 2, 0x369CF147u);
    // 1050px / 4 = 262 full + 2px partial across 2 chunks
    AssertPixelateMatchesReference(1050, 13, IntRect{-10, 1, 1070, 11}, 4, 0x55AA33CCu);
    // Exercises block > 4096 uint64_t fallback and >256-pixel SIMD flush path
    AssertPixelateMatchesReference(4097, 2, IntRect{0, 0, 4097, 2}, 5000, 0x77777777u);
    AssertPixelateMatchesReference(4097, 2, IntRect{0, 0, 4097, 2}, INT_MAX, 0x88888888u);
}

SWIFTSHOT_TEST(PixelateFilter_HandlesSinglePixelAndDegenerateRegions) {
    AssertPixelateMatchesReference(1, 1, IntRect{0, 0, 1, 1}, 10, 0x11111111u);
    AssertPixelateMatchesReference(1, 1, IntRect{0, 0, 1, 1}, INT_MAX, 0x22222222u);
    AssertPixelateMatchesReference(16, 16, IntRect{5, 5, 1, 1}, 10, 0x33333333u);
    AssertPixelateMatchesReference(16, 16, IntRect{0, 0, 16, 16}, -10, 0x44444444u);

    // Completely outside region must leave buffer untouched.
    PixelBuffer buf = PixelBuffer::Create(8, 8);
    FillDeterministicPattern(buf, 0x55555555u);
    const PixelBuffer before = buf.DeepCopy();
    PixelateFilter::ApplyInPlace(buf, IntRect{100, 100, 50, 50}, 10);
    ASSERT_TRUE(buf.pixels == before.pixels);
}

SWIFTSHOT_TEST(PixelBuffer_CropContiguousFastPathMatchesExpectedRows) {
    PixelBuffer src = PixelBuffer::Create(37, 23);
    ASSERT_FALSE(src.empty());
    FillDeterministicPattern(src, 0xDEADBEEFu);

    // Full-width horizontal slice triggers contiguous single-memcpy fast path.
    const PixelBuffer slice = src.Crop(IntRect{0, 5, 37, 11});
    ASSERT_EQ(slice.width, 37);
    ASSERT_EQ(slice.height, 11);
    ASSERT_EQ(slice.stride, src.stride);
    for (int y = 0; y < 11; ++y) {
        const size_t srcOff = static_cast<size_t>(y + 5) * static_cast<size_t>(src.stride);
        const size_t dstOff = static_cast<size_t>(y) * static_cast<size_t>(slice.stride);
        for (int x = 0; x < src.stride; ++x) {
            ASSERT_EQ(slice.pixels[dstOff + static_cast<size_t>(x)], src.pixels[srcOff + static_cast<size_t>(x)]);
        }
    }

    // Full-buffer crop also triggers contiguous fast path.
    const PixelBuffer full = src.Crop(IntRect{-10, -10, 100, 100});
    ASSERT_EQ(full.width, src.width);
    ASSERT_EQ(full.height, src.height);
    ASSERT_TRUE(full.pixels == src.pixels);
}

SWIFTSHOT_TEST(PixelateFilter_BitExact1080pAndThroughputLog) {
    // 1920x1080 bit-exact verification (b=10) + timing for 1080p (b=10, b=4) and 4K (b=10).
    PixelBuffer hd = PixelBuffer::Create(1920, 1080);
    ASSERT_FALSE(hd.empty());
    FillDeterministicPattern(hd, 0xA1B2C3D4u);

    PixelBuffer hdRef = hd.DeepCopy();
    PixelBuffer hdB4 = hd.DeepCopy();

    const IntRect hdRect{0, 0, 1920, 1080};
    const auto t0 = std::chrono::steady_clock::now();
    PixelateFilter::ApplyInPlace(hd, hdRect, 10);
    const auto t1 = std::chrono::steady_clock::now();
    NaivePixelateReference(hdRef, hdRect, 10);
    ASSERT_TRUE(hd.pixels == hdRef.pixels);

    const auto t2 = std::chrono::steady_clock::now();
    PixelateFilter::ApplyInPlace(hdB4, hdRect, 4);
    const auto t3 = std::chrono::steady_clock::now();

    PixelBuffer uhd = PixelBuffer::Create(3840, 2160);
    ASSERT_FALSE(uhd.empty());
    FillDeterministicPattern(uhd, 0xCAFEBABEu);
    const IntRect uhdRect{0, 0, 3840, 2160};
    const auto t4 = std::chrono::steady_clock::now();
    PixelateFilter::ApplyInPlace(uhd, uhdRect, 10);
    const auto t5 = std::chrono::steady_clock::now();

    const double hd10Ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double hd4Ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
    const double uhd10Ms = std::chrono::duration<double, std::milli>(t5 - t4).count();
    const double hdMp = (1920.0 * 1080.0) / 1e6;
    const double uhdMp = (3840.0 * 2160.0) / 1e6;

    std::cout << std::fixed << std::setprecision(3)
              << "  [BENCH] 1920x1080 (b=10): " << hd10Ms << " ms (" << (hdMp / (std::max(hd10Ms, 1e-6) / 1000.0)) << " MP/s)\n"
              << "  [BENCH] 1920x1080 (b=4):  " << hd4Ms << " ms (" << (hdMp / (std::max(hd4Ms, 1e-6) / 1000.0)) << " MP/s)\n"
              << "  [BENCH] 3840x2160 (b=10): " << uhd10Ms << " ms (" << (uhdMp / (std::max(uhd10Ms, 1e-6) / 1000.0)) << " MP/s)\n";
}
