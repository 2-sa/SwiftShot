#define SWIFTSHOT_TEST_MAIN
#include "TestRunner.hpp"

#include "core/Geometry.hpp"
#include "core/Imaging.hpp"

using swiftshot::IntRect;
using swiftshot::PixelBuffer;
using swiftshot::PixelBufferView;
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

SWIFTSHOT_TEST(PixelBuffer_SubView_NormalClippedNegativeAndOutOfBounds) {
    PixelBuffer emptyBuf;
    ASSERT_TRUE(emptyBuf.View().empty());
    ASSERT_TRUE(emptyBuf.SubView(IntRect{0, 0, 2, 2}).empty());

    PixelBuffer src = PixelBuffer::Create(6, 5);
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 6; ++x) {
            uint8_t* px = src.pixels.data() + static_cast<size_t>(y) * src.stride + static_cast<size_t>(x) * 4;
            px[0] = static_cast<uint8_t>(x);
            px[1] = static_cast<uint8_t>(y);
            px[2] = static_cast<uint8_t>(x + y);
            px[3] = 0xFF;
        }
    }

    // Normal interior sub-view: zero-copy pointer and parent stride.
    const PixelBufferView normal = src.SubView(IntRect{2, 1, 3, 2});
    ASSERT_TRUE(!normal.empty());
    ASSERT_EQ(normal.width, 3);
    ASSERT_EQ(normal.height, 2);
    ASSERT_EQ(normal.stride, src.stride);
    ASSERT_EQ(normal.data, src.pixels.data() + static_cast<size_t>(1) * src.stride + static_cast<size_t>(2) * 4);
    // Verify top-left (2,1) and bottom-right (4,2) pixels match.
    ASSERT_EQ(normal.data[0], static_cast<uint8_t>(2));
    ASSERT_EQ(normal.data[1], static_cast<uint8_t>(1));
    const uint8_t* br = normal.data + static_cast<size_t>(1) * normal.stride + static_cast<size_t>(2) * 4;
    ASSERT_EQ(br[0], static_cast<uint8_t>(4));
    ASSERT_EQ(br[1], static_cast<uint8_t>(2));

    // Negative coordinates clipped to top-left origin.
    const PixelBufferView neg = src.SubView(IntRect{-3, -2, 5, 4});
    ASSERT_TRUE(!neg.empty());
    ASSERT_EQ(neg.width, 2);
    ASSERT_EQ(neg.height, 2);
    ASSERT_EQ(neg.stride, src.stride);
    ASSERT_EQ(neg.data, src.pixels.data());

    // Bottom-right overflow clipped to bounds.
    const PixelBufferView clipped = src.SubView(IntRect{4, 3, 10, 10});
    ASSERT_TRUE(!clipped.empty());
    ASSERT_EQ(clipped.width, 2);
    ASSERT_EQ(clipped.height, 2);
    ASSERT_EQ(clipped.data[0], static_cast<uint8_t>(4));
    ASSERT_EQ(clipped.data[1], static_cast<uint8_t>(3));

    // Completely out of bounds returns empty view.
    ASSERT_TRUE(src.SubView(IntRect{6, 0, 2, 2}).empty());
    ASSERT_TRUE(src.SubView(IntRect{-10, -10, 5, 5}).empty());
    ASSERT_TRUE(src.SubView(IntRect{1, 1, 0, 2}).empty());
}

SWIFTSHOT_TEST(PixelBuffer_OddWidth4097x2161_SubViewAndCropSafety) {
    constexpr int kW = 4097;
    constexpr int kH = 2161;
    PixelBuffer src = PixelBuffer::Create(kW, kH);
    ASSERT_TRUE(!src.empty());
    ASSERT_EQ(src.stride, kW * 4);

    // Stamp sentinel pixels at origin, interior, and bottom-right odd corner.
    auto stamp = [&](int x, int y, uint8_t b, uint8_t g, uint8_t r) {
        uint8_t* px = src.pixels.data() + static_cast<size_t>(y) * src.stride + static_cast<size_t>(x) * 4;
        px[0] = b;
        px[1] = g;
        px[2] = r;
        px[3] = 0xFF;
    };
    stamp(0, 0, 11, 22, 33);
    stamp(1, 1, 44, 55, 66);
    stamp(kW - 1, kH - 1, 77, 88, 99);

    // Full-width contiguous Crop fast path.
    PixelBuffer fullWidthCrop = src.Crop(IntRect{0, 1, kW, kH - 1});
    ASSERT_EQ(fullWidthCrop.width, kW);
    ASSERT_EQ(fullWidthCrop.height, kH - 1);
    const uint8_t* fwLast = fullWidthCrop.pixels.data()
        + static_cast<size_t>(kH - 2) * fullWidthCrop.stride
        + static_cast<size_t>(kW - 1) * 4;
    ASSERT_EQ(fwLast[0], static_cast<uint8_t>(77));
    ASSERT_EQ(fwLast[1], static_cast<uint8_t>(88));
    ASSERT_EQ(fwLast[2], static_cast<uint8_t>(99));

    // Odd-origin, odd-dimension SubView reaching the exact bottom-right corner.
    const PixelBufferView sub = src.SubView(IntRect{1, 1, kW - 1, kH - 1});
    ASSERT_TRUE(!sub.empty());
    ASSERT_EQ(sub.width, kW - 1);
    ASSERT_EQ(sub.height, kH - 1);
    ASSERT_EQ(sub.stride, src.stride);
    ASSERT_EQ(sub.data[0], static_cast<uint8_t>(44));
    ASSERT_EQ(sub.data[1], static_cast<uint8_t>(55));
    ASSERT_EQ(sub.data[2], static_cast<uint8_t>(66));
    const uint8_t* subLast = sub.data
        + static_cast<size_t>(sub.height - 1) * sub.stride
        + static_cast<size_t>(sub.width - 1) * 4;
    ASSERT_EQ(subLast[0], static_cast<uint8_t>(77));
    ASSERT_EQ(subLast[1], static_cast<uint8_t>(88));
    ASSERT_EQ(subLast[2], static_cast<uint8_t>(99));
}
