#define SWIFTSHOT_TEST_MAIN
#include "TestRunner.hpp"

#include "core/Geometry.hpp"
#include "core/Imaging.hpp"

using swiftshot::IntRect;
using swiftshot::PixelBuffer;
using swiftshot::PixelateFilter;
using swiftshot::ScreenCoordinateMapper;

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
