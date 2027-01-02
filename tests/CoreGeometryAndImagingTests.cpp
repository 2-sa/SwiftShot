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

SWIFTSHOT_TEST(PixelBuffer_BlitFromClipsAndPreservesOutside) {
    PixelBuffer dst = PixelBuffer::Create(6, 6);
    for (size_t i = 0; i < dst.pixels.size(); ++i) {
        dst.pixels[i] = static_cast<uint8_t>(i & 0xFF);
    }
    PixelBuffer patch = PixelBuffer::Create(3, 3);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            uint8_t* px = patch.pixels.data() + static_cast<size_t>(y) * patch.stride + static_cast<size_t>(x) * 4;
            px[0] = static_cast<uint8_t>(10 + x);
            px[1] = static_cast<uint8_t>(20 + y);
            px[2] = 0xEE;
            px[3] = 0xFF;
        }
    }

    // Blit partially off-bounds at (-1, 4): should write clipped 2x2 region at (0, 4)..(1, 5).
    ASSERT_TRUE(dst.BlitFrom(patch, -1, 4));
    const uint8_t* p04 = dst.pixels.data() + 4 * dst.stride + 0 * 4;
    ASSERT_EQ(p04[0], static_cast<uint8_t>(11)); // patch(1, 0)
    ASSERT_EQ(p04[1], static_cast<uint8_t>(20));
    ASSERT_EQ(p04[2], static_cast<uint8_t>(0xEE));
    const uint8_t* p15 = dst.pixels.data() + 5 * dst.stride + 1 * 4;
    ASSERT_EQ(p15[0], static_cast<uint8_t>(12)); // patch(2, 1)
    ASSERT_EQ(p15[1], static_cast<uint8_t>(21));
    // Completely outside returns false and does not crash.
    ASSERT_TRUE(!dst.BlitFrom(patch, 10, 10));
    ASSERT_TRUE(!dst.BlitFrom(patch, -3, -3));
}

SWIFTSHOT_TEST(PixelatePatch_OverlappingCommitUndoRedoUndoRestoresBitExactPixels) {
    // 4K-width-proportional odd-coordinate overlapping test (3840x2160-like odd rects).
    const int w = 513;
    const int h = 387;
    PixelBuffer canvas = PixelBuffer::Create(w, h);
    for (int y = 0; y < h; ++y) {
        uint8_t* row = canvas.pixels.data() + static_cast<size_t>(y) * canvas.stride;
        for (int x = 0; x < w; ++x) {
            uint8_t* px = row + static_cast<size_t>(x) * 4;
            px[0] = static_cast<uint8_t>((x * 7 + y * 3) & 0xFF);
            px[1] = static_cast<uint8_t>((x * 11 + y * 5) & 0xFF);
            px[2] = static_cast<uint8_t>((x * 13 + y * 17) & 0xFF);
            px[3] = 0xFF;
        }
    }
    const std::vector<uint8_t> original = canvas.pixels;

    struct Patch {
        IntRect rect;
        PixelBuffer before;
    };
    std::vector<Patch> patches;
    const uint8_t* const basePtr = canvas.pixels.data();

    const IntRect r1{37, 41, 173, 129};
    const IntRect r2{111, 89, 197, 151}; // Overlaps r1
    const IntRect r3{19, 17, 255, 211};  // Overlaps both r1 and r2

    auto commit = [&](const IntRect& r, int blockSize) {
        PixelBuffer before = canvas.Crop(r);
        ASSERT_TRUE(!before.empty());
        ASSERT_TRUE(before.pixels.size() < canvas.pixels.size());
        PixelateFilter::ApplyInPlace(canvas, r, blockSize);
        patches.push_back(Patch{r, std::move(before)});
    };
    auto undo = [&]() {
        ASSERT_TRUE(!patches.empty());
        Patch p = std::move(patches.back());
        patches.pop_back();
        ASSERT_TRUE(canvas.BlitFrom(p.before, p.rect.x, p.rect.y));
    };

    commit(r1, 10);
    const std::vector<uint8_t> afterR1 = canvas.pixels;
    ASSERT_TRUE(afterR1 != original);

    commit(r2, 12);
    const std::vector<uint8_t> afterR2 = canvas.pixels;
    ASSERT_TRUE(afterR2 != afterR1);

    commit(r3, 8);
    const std::vector<uint8_t> afterR3 = canvas.pixels;
    ASSERT_TRUE(afterR3 != afterR2);

    // Undo r3 -> exact afterR2
    undo();
    ASSERT_TRUE(canvas.pixels == afterR2);

    // Redo r3 -> exact afterR3
    commit(r3, 8);
    ASSERT_TRUE(canvas.pixels == afterR3);

    // Undo r3 -> r2 -> r1 -> bit-exact original, and canvas buffer was never reallocated.
    undo();
    ASSERT_TRUE(canvas.pixels == afterR2);
    undo();
    ASSERT_TRUE(canvas.pixels == afterR1);
    undo();
    ASSERT_TRUE(canvas.pixels == original);
    ASSERT_TRUE(canvas.pixels.data() == basePtr);
}
