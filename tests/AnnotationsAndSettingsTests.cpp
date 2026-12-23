#include "TestRunner.hpp"

#include "core/Annotations.hpp"
#include "core/Settings.hpp"
#include "core/ToolbarPositioner.hpp"

#include <filesystem>
#include <fstream>

using snapzero::AnnotationItem;
using snapzero::AppSettings;
using snapzero::ColorRgba;
using snapzero::ImageFormat;
using snapzero::IntRect;
using snapzero::SettingsStore;
using snapzero::ToolKind;
using snapzero::ToolbarPositioner;
using snapzero::UndoRedoStack;

SNAPZERO_TEST(ColorRgba_ParsesAndFormatsHex) {
    const ColorRgba c = ColorRgba::FromHex("#5865F2");
    ASSERT_EQ(c.r, static_cast<uint8_t>(0x58));
    ASSERT_EQ(c.g, static_cast<uint8_t>(0x65));
    ASSERT_EQ(c.b, static_cast<uint8_t>(0xF2));
    ASSERT_EQ(c.ToHex(), std::string("#5865F2"));
    const ColorRgba fb = ColorRgba::FromHex("bad", c);
    ASSERT_EQ(fb, c);
}

SNAPZERO_TEST(UndoRedoStack_PushUndoRedoAndBranchClear) {
    UndoRedoStack stack;
    ASSERT_FALSE(stack.CanUndo());
    ASSERT_FALSE(stack.CanRedo());
    ASSERT_FALSE(stack.Undo());

    AnnotationItem a;
    a.tool = ToolKind::Pen;
    stack.Push(a);

    AnnotationItem b;
    b.tool = ToolKind::Arrow;
    stack.Push(b);

    ASSERT_EQ(stack.Items().size(), static_cast<size_t>(2));
    ASSERT_TRUE(stack.Undo());
    ASSERT_EQ(stack.Items().size(), static_cast<size_t>(1));
    ASSERT_TRUE(stack.CanRedo());
    ASSERT_TRUE(stack.Redo());
    ASSERT_EQ(stack.Items().size(), static_cast<size_t>(2));

    ASSERT_TRUE(stack.Undo());
    AnnotationItem c;
    c.tool = ToolKind::Rectangle;
    stack.Push(c);
    ASSERT_FALSE(stack.CanRedo());
    ASSERT_EQ(stack.Items().back().tool, ToolKind::Rectangle);
}

SNAPZERO_TEST(ToolbarPositioner_PlacesBarsAndClampsNearEdges) {
    const IntRect monitor{0, 0, 1920, 1080};
    const IntRect sel{400, 300, 500, 300};
    const auto layout = ToolbarPositioner::Compute(sel, monitor, 113, 38, 38, 303);
    ASSERT_EQ(layout.horizontalRect.y, sel.bottom() + ToolbarPositioner::Gap);
    ASSERT_EQ(layout.verticalRect.x, sel.right() + ToolbarPositioner::Gap);

    // Near bottom-right corner: must flip and stay inside monitor.
    const IntRect corner{1800, 980, 110, 90};
    const auto clamped = ToolbarPositioner::Compute(corner, monitor, 113, 38, 38, 303);
    ASSERT_TRUE(clamped.horizontalRect.bottom() <= monitor.bottom());
    ASSERT_TRUE(clamped.verticalRect.right() <= monitor.right());
    ASSERT_TRUE(clamped.horizontalRect.x >= monitor.x);
    ASSERT_TRUE(clamped.verticalRect.y >= monitor.y);
}

SNAPZERO_TEST(SettingsStore_RoundTripsArabicPathsAndHandlesCorruptFile) {
    const auto tmpDir = std::filesystem::temp_directory_path() / "snapzero_test_settings";
    std::filesystem::remove_all(tmpDir);
    const auto path = tmpDir / "settings.ini";
    SettingsStore store(path);

    // Missing file returns defaults.
    const AppSettings def = store.Load();
    ASSERT_EQ(def.hotkeyVirtualKey, static_cast<uint32_t>(0x2C));
    ASSERT_EQ(def.defaultFormat, ImageFormat::Png);

    // Round-trip including Arabic directory name.
    AppSettings saved = def;
    saved.hotkeyModifiers = 0x0002 | 0x0004;
    saved.hotkeyVirtualKey = 'S';
    saved.saveDirectory = L"C:\\Users\\Test\\صور\\SnapZero";
    saved.defaultFormat = ImageFormat::Jpg;
    saved.startWithWindows = true;
    saved.defaultColorHex = "#5865F2";
    ASSERT_TRUE(store.Save(saved));

    const AppSettings loaded = store.Load();
    ASSERT_EQ(loaded.hotkeyModifiers, saved.hotkeyModifiers);
    ASSERT_EQ(loaded.hotkeyVirtualKey, saved.hotkeyVirtualKey);
    ASSERT_EQ(loaded.saveDirectory, saved.saveDirectory);
    ASSERT_EQ(loaded.defaultFormat, ImageFormat::Jpg);
    ASSERT_TRUE(loaded.startWithWindows);
    ASSERT_EQ(loaded.defaultColorHex, std::string("#5865F2"));

    // Corrupt file falls back gracefully without throwing.
    {
        std::ofstream bad(path, std::ios::binary | std::ios::trunc);
        bad << "hotkeyVirtualKey=notanumber\n";
        bad << "garbage_line_without_equals\n";
    }
    const AppSettings recovered = store.Load();
    ASSERT_EQ(recovered.hotkeyVirtualKey, static_cast<uint32_t>(0x2C));

    std::filesystem::remove_all(tmpDir);
}
