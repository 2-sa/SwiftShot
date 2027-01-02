#include "TestRunner.hpp"

#include "core/Annotations.hpp"
#include "core/Settings.hpp"
#include "core/ToolbarPositioner.hpp"

#include <filesystem>
#include <fstream>

using swiftshot::AnnotationItem;
using swiftshot::AppSettings;
using swiftshot::ColorRgba;
using swiftshot::ImageFormat;
using swiftshot::IntRect;
using swiftshot::SettingsStore;
using swiftshot::ToolKind;
using swiftshot::ToolbarPositioner;
using swiftshot::UndoRedoStack;

SWIFTSHOT_TEST(ColorRgba_ParsesAndFormatsHex) {
    const ColorRgba c = ColorRgba::FromHex("#5865F2");
    ASSERT_EQ(c.r, static_cast<uint8_t>(0x58));
    ASSERT_EQ(c.g, static_cast<uint8_t>(0x65));
    ASSERT_EQ(c.b, static_cast<uint8_t>(0xF2));
    ASSERT_EQ(c.ToHex(), std::string("#5865F2"));
    const ColorRgba fb = ColorRgba::FromHex("bad", c);
    ASSERT_EQ(fb, c);
}

SWIFTSHOT_TEST(ColorRgba_HsvRoundTripAndPrimaries) {
    const char* samples[] = {
        "#FF0000", "#00FF00", "#0000FF", "#5865F2", "#FFFFFF", "#000000", "#808080"
    };
    for (const char* hex : samples) {
        const ColorRgba orig = ColorRgba::FromHex(hex);
        const auto hsv = orig.ToHsv();
        const ColorRgba roundTrip = ColorRgba::FromHsv(hsv.h, hsv.s, hsv.v, orig.a);
        ASSERT_EQ(roundTrip, orig);
    }
}

SWIFTSHOT_TEST(ColorRgba_ToHexAndFromHsvExhaustiveEdges) {
    // Hex formatting across boundary channel values.
    ASSERT_EQ((ColorRgba{0x00, 0x00, 0x00, 0xFF}).ToHex(), std::string("#000000"));
    ASSERT_EQ((ColorRgba{0xFF, 0xFF, 0xFF, 0xFF}).ToHex(), std::string("#FFFFFF"));
    ASSERT_EQ((ColorRgba{0x09, 0x0A, 0xF0, 0xFF}).ToHex(), std::string("#090AF0"));
    ASSERT_EQ((ColorRgba{0x12, 0xAB, 0xCD, 0x80}).ToHex(), std::string("#12ABCD"));

    // All 6 HSV sectors (0, 60, 120, 180, 240, 300) and wrap-around / negative hues.
    ASSERT_EQ(ColorRgba::FromHsv(0.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FF0000"));
    ASSERT_EQ(ColorRgba::FromHsv(60.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FFFF00"));
    ASSERT_EQ(ColorRgba::FromHsv(120.0f, 1.0f, 1.0f), ColorRgba::FromHex("#00FF00"));
    ASSERT_EQ(ColorRgba::FromHsv(180.0f, 1.0f, 1.0f), ColorRgba::FromHex("#00FFFF"));
    ASSERT_EQ(ColorRgba::FromHsv(240.0f, 1.0f, 1.0f), ColorRgba::FromHex("#0000FF"));
    ASSERT_EQ(ColorRgba::FromHsv(300.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FF00FF"));

    // Wrap-around and negative hues.
    ASSERT_EQ(ColorRgba::FromHsv(360.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FF0000"));
    ASSERT_EQ(ColorRgba::FromHsv(420.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FFFF00"));
    ASSERT_EQ(ColorRgba::FromHsv(720.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FF0000"));
    ASSERT_EQ(ColorRgba::FromHsv(-60.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FF00FF"));
    ASSERT_EQ(ColorRgba::FromHsv(-120.0f, 1.0f, 1.0f), ColorRgba::FromHex("#0000FF"));
    ASSERT_EQ(ColorRgba::FromHsv(-360.0f, 1.0f, 1.0f), ColorRgba::FromHex("#FF0000"));
    ASSERT_EQ(ColorRgba::FromHsv(-480.0f, 1.0f, 1.0f), ColorRgba::FromHex("#0000FF"));

    // Grays (saturation = 0) and out-of-range S/V clamping.
    for (int v = 0; v <= 255; v += 15) {
        const float vf = static_cast<float>(v) / 255.0f;
        const ColorRgba gray = ColorRgba::FromHsv(137.0f, 0.0f, vf);
        ASSERT_EQ(gray.r, static_cast<uint8_t>(v));
        ASSERT_EQ(gray.g, static_cast<uint8_t>(v));
        ASSERT_EQ(gray.b, static_cast<uint8_t>(v));
        ASSERT_EQ(gray.ToHex(), (ColorRgba{static_cast<uint8_t>(v), static_cast<uint8_t>(v), static_cast<uint8_t>(v), 0xFF}).ToHex());
    }
    ASSERT_EQ(ColorRgba::FromHsv(120.0f, 2.0f, 2.0f), ColorRgba::FromHex("#00FF00"));
    ASSERT_EQ(ColorRgba::FromHsv(120.0f, -1.0f, -1.0f), ColorRgba::FromHex("#000000"));

    // Dense RGB grid round-trip (17x17x17 = 4,913 colors).
    for (int r = 0; r <= 255; r += 15) {
        for (int g = 0; g <= 255; g += 15) {
            for (int b = 0; b <= 255; b += 15) {
                const ColorRgba orig{static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), 0xFF};
                const auto hsv = orig.ToHsv();
                const ColorRgba rt = ColorRgba::FromHsv(hsv.h, hsv.s, hsv.v, orig.a);
                ASSERT_EQ(rt, orig);
            }
        }
    }
}

SWIFTSHOT_TEST(UndoRedoStack_PushUndoRedoAndBranchClear) {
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

SWIFTSHOT_TEST(ToolbarPositioner_PlacesBarsAndClampsNearEdges) {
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

SWIFTSHOT_TEST(SettingsStore_RoundTripsArabicPathsAndHandlesCorruptFile) {
    const auto tmpDir = std::filesystem::temp_directory_path() / "swiftshot_test_settings";
    std::filesystem::remove_all(tmpDir);
    const auto path = tmpDir / "settings.ini";
    SettingsStore store(path);

    // Missing file returns defaults.
    const AppSettings def = store.Load();
    ASSERT_EQ(def.hotkeyVirtualKey, static_cast<uint32_t>(0x2C));
    ASSERT_EQ(def.defaultFormat, ImageFormat::Png);
    ASSERT_TRUE(def.startWithWindows);
    ASSERT_TRUE(def.showNotifications);
    ASSERT_TRUE(def.autoUpdateOnStartup);

    // Round-trip including Arabic directory name and disabling startWithWindows.
    AppSettings saved = def;
    saved.hotkeyModifiers = 0x0002 | 0x0004;
    saved.hotkeyVirtualKey = 'S';
    saved.saveDirectory = L"C:\\Users\\Test\\صور\\SwiftShot";
    saved.defaultFormat = ImageFormat::Jpg;
    saved.startWithWindows = false;
    saved.showNotifications = false;
    saved.autoUpdateOnStartup = false;
    saved.defaultColorHex = "#5865F2";
    ASSERT_TRUE(store.Save(saved));

    const AppSettings loaded = store.Load();
    ASSERT_EQ(loaded.hotkeyModifiers, saved.hotkeyModifiers);
    ASSERT_EQ(loaded.hotkeyVirtualKey, saved.hotkeyVirtualKey);
    ASSERT_EQ(loaded.saveDirectory, saved.saveDirectory);
    ASSERT_EQ(loaded.defaultFormat, ImageFormat::Jpg);
    ASSERT_FALSE(loaded.startWithWindows);
    ASSERT_FALSE(loaded.showNotifications);
    ASSERT_FALSE(loaded.autoUpdateOnStartup);
    ASSERT_EQ(loaded.defaultColorHex, std::string("#5865F2"));

    // UTF-8 BOM on line 1 and out-of-range modifier bits must be handled safely.
    {
        std::ofstream bom(path, std::ios::binary | std::ios::trunc);
        bom << "\xEF\xBB\xBFhotkeyModifiers=65535\n";
        bom << "hotkeyVirtualKey=46\n";
    }
    const AppSettings fromBom = store.Load();
    ASSERT_EQ(fromBom.hotkeyModifiers, static_cast<uint32_t>(0x000Fu));
    ASSERT_EQ(fromBom.hotkeyVirtualKey, static_cast<uint32_t>(46));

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

SWIFTSHOT_TEST(ToolbarPositioner_TrayMenuRespectsAllFourTaskbarEdges) {
    using swiftshot::TaskbarEdge;
    constexpr int w = 168;
    constexpr int h = 178;
    constexpr int gap = 6;

    // Right taskbar (workArea ends at 1860).
    const IntRect workRight{0, 0, 1860, 1080};
    const IntRect rRight = ToolbarPositioner::ComputeTrayMenuRect(1890, 900, workRight, TaskbarEdge::Right, w, h, gap);
    ASSERT_EQ(rRight.right(), workRight.right() - gap);
    ASSERT_TRUE(rRight.y >= workRight.y + gap && rRight.bottom() <= workRight.bottom() - gap);

    // Left taskbar (workArea starts at 60).
    const IntRect workLeft{60, 0, 1860, 1080};
    const IntRect rLeft = ToolbarPositioner::ComputeTrayMenuRect(30, 1060, workLeft, TaskbarEdge::Left, w, h, gap);
    ASSERT_EQ(rLeft.x, workLeft.x + gap);
    ASSERT_TRUE(rLeft.bottom() <= workLeft.bottom() - gap);

    // Bottom taskbar (workArea bottom is 1032).
    const IntRect workBottom{0, 0, 1920, 1032};
    const IntRect rBottom = ToolbarPositioner::ComputeTrayMenuRect(1900, 1056, workBottom, TaskbarEdge::Bottom, w, h, gap);
    ASSERT_EQ(rBottom.bottom(), workBottom.bottom() - gap);
    ASSERT_TRUE(rBottom.right() <= workBottom.right() - gap);

    // Top taskbar (workArea starts at y = 48).
    const IntRect workTop{0, 48, 1920, 1032};
    const IntRect rTop = ToolbarPositioner::ComputeTrayMenuRect(1800, 20, workTop, TaskbarEdge::Top, w, h, gap);
    ASSERT_EQ(rTop.y, workTop.y + gap);
    ASSERT_TRUE(rTop.x >= workTop.x + gap && rTop.right() <= workTop.right() - gap);
}

SWIFTSHOT_TEST(ToolbarPositioner_HandlesNegativeMultiMonitorCoords) {
    const IntRect leftMonitor{-1920, -1080, 1920, 1080};
    const IntRect sel{-1500, -800, 400, 300};
    const auto layout = ToolbarPositioner::Compute(sel, leftMonitor, 142, 38, 38, 302);
    ASSERT_TRUE(layout.horizontalRect.x >= leftMonitor.x && layout.horizontalRect.right() <= leftMonitor.right());
    ASSERT_TRUE(layout.horizontalRect.y >= leftMonitor.y && layout.horizontalRect.bottom() <= leftMonitor.bottom());
    ASSERT_TRUE(layout.verticalRect.x >= leftMonitor.x && layout.verticalRect.right() <= leftMonitor.right());
    ASSERT_TRUE(layout.verticalRect.y >= leftMonitor.y && layout.verticalRect.bottom() <= leftMonitor.bottom());
}

SWIFTSHOT_TEST(SettingsStore_SanitizesInvalidVkAndLineBreaks) {
    const auto tmpDir = std::filesystem::temp_directory_path() / "swiftshot_test_sanitize";
    std::filesystem::remove_all(tmpDir);
    const auto path = tmpDir / "settings.json";
    SettingsStore store(path);

    AppSettings s = AppSettings::CreateDefault();
    s.saveDirectory = L"C:\\Shots\r\nstartWithWindows=0";
    s.defaultColorHex = "#5865F2\n";
    s.startWithWindows = true;
    ASSERT_TRUE(store.Save(s));

    const AppSettings loaded = store.Load();
    ASSERT_TRUE(loaded.startWithWindows);
    ASSERT_TRUE(loaded.saveDirectory.find(L'\n') == std::wstring::npos);
    ASSERT_TRUE(loaded.saveDirectory.find(L'\r') == std::wstring::npos);
    ASSERT_EQ(loaded.defaultColorHex, std::string("#5865F2"));

    {
        std::ofstream badVk(path, std::ios::binary | std::ios::trunc);
        badVk << "hotkeyVirtualKey=999\n";
    }
    const AppSettings clamped = store.Load();
    ASSERT_EQ(clamped.hotkeyVirtualKey, static_cast<uint32_t>(0x2C));

    std::filesystem::remove_all(tmpDir);
}
