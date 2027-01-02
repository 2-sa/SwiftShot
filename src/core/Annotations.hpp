#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace swiftshot {

enum class ToolKind {
    Pen,
    Line,
    Arrow,
    Rectangle,
    Highlighter,
    Text,
    Pixelate,
};

struct ColorHsv {
    float h = 0.0f; // [0, 360)
    float s = 1.0f; // [0, 1]
    float v = 1.0f; // [0, 1]
};

struct ColorRgba {
    uint8_t r = 0xFF;
    uint8_t g = 0x2D;
    uint8_t b = 0x2D;
    uint8_t a = 0xFF;

    static ColorRgba FromHex(std::string_view hex, ColorRgba fallback = ColorRgba{}) noexcept;
    static ColorRgba FromHsv(float h, float s, float v, uint8_t a = 255) noexcept;
    ColorHsv ToHsv() const noexcept;
    std::string ToHex() const;
    bool operator==(const ColorRgba& other) const noexcept;
};

struct PointF {
    float x = 0.0f;
    float y = 0.0f;
};

struct AnnotationItem {
    uint64_t id = 0;
    ToolKind tool = ToolKind::Pen;
    ColorRgba color{};
    float strokeWidth = 3.0f;
    std::vector<PointF> points;
    PointF start{};
    PointF end{};
    std::wstring text;
    float fontSize = 18.0f;
    int pixelBlockSize = 10;
};

class UndoRedoStack {
public:
    void Push(AnnotationItem item);
    bool Undo();
    bool Redo();
    void Clear() noexcept;

    bool CanUndo() const noexcept { return !_items.empty(); }
    bool CanRedo() const noexcept { return !_redo.empty(); }
    const std::vector<AnnotationItem>& Items() const noexcept { return _items; }

private:
    std::vector<AnnotationItem> _items;
    std::vector<AnnotationItem> _redo;
    uint64_t _nextId = 0;
};

} // namespace swiftshot
