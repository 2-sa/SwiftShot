#include "TestRunner.hpp"

#include "core/Annotations.hpp"
#include "core/Imaging.hpp"
#include "core/UpdateManifest.hpp"

#include <string>

using swiftshot::AnnotationItem;
using swiftshot::GitHubReleaseParser;
using swiftshot::IntRect;
using swiftshot::PixelBuffer;
using swiftshot::PixelateFilter;
using swiftshot::ToolKind;
using swiftshot::UndoRedoStack;
using swiftshot::UpdateReleaseInfo;

SWIFTSHOT_TEST(Stress_PixelBufferClearFreesCapacity) {
    for (int i = 0; i < 200; ++i) {
        PixelBuffer buf = PixelBuffer::Create(64, 64);
        ASSERT_FALSE(buf.empty());
        PixelBuffer copy = buf.DeepCopy();
        PixelBuffer crop = copy.Crop(IntRect{8, 8, 32, 32});
        PixelateFilter::ApplyInPlace(crop, IntRect{0, 0, 32, 32}, 4);
        crop.Clear();
        copy.Clear();
        buf.Clear();
        ASSERT_EQ(buf.pixels.capacity(), static_cast<size_t>(0));
        ASSERT_EQ(copy.pixels.capacity(), static_cast<size_t>(0));
        ASSERT_EQ(crop.pixels.capacity(), static_cast<size_t>(0));
    }
}

SWIFTSHOT_TEST(Stress_UndoRedoStackCyclesCleanly) {
    UndoRedoStack stack;
    for (int i = 0; i < 500; ++i) {
        AnnotationItem item;
        item.tool = ToolKind::Pen;
        item.points.push_back(swiftshot::PointF{static_cast<float>(i), static_cast<float>(i)});
        stack.Push(std::move(item));
    }
    ASSERT_EQ(stack.Items().size(), static_cast<size_t>(500));
    for (int i = 0; i < 500; ++i) {
        ASSERT_TRUE(stack.Undo());
    }
    ASSERT_FALSE(stack.CanUndo());
    ASSERT_TRUE(stack.CanRedo());
    stack.Clear();
    ASSERT_FALSE(stack.CanRedo());
    ASSERT_EQ(stack.Items().size(), static_cast<size_t>(0));
}

SWIFTSHOT_TEST(Hardening_DeeplyNestedJsonReturnsFalseSafely) {
    std::string nested;
    for (int i = 0; i < 100; ++i) nested.push_back('[');
    for (int i = 0; i < 100; ++i) nested.push_back(']');
    UpdateReleaseInfo out;
    ASSERT_FALSE(GitHubReleaseParser::TryParseLatestRelease(nested, out));
}

SWIFTSHOT_TEST(Hardening_ExcessivePixelBufferDimensionsReturnEmpty) {
    PixelBuffer huge = PixelBuffer::Create(100000, 100000);
    ASSERT_TRUE(huge.empty());
    PixelBuffer neg = PixelBuffer::Create(-10, 100);
    ASSERT_TRUE(neg.empty());
    PixelBuffer zero = PixelBuffer::Create(0, 100);
    ASSERT_TRUE(zero.empty());
}
