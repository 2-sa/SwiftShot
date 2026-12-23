#include "core/Annotations.hpp"

#include <cstdio>

namespace swiftshot {

namespace {
int HexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}
} // namespace

ColorRgba ColorRgba::FromHex(std::string_view hex, ColorRgba fallback) noexcept {
    if (!hex.empty() && hex.front() == '#') {
        hex.remove_prefix(1);
    }
    if (hex.size() != 6) {
        return fallback;
    }
    const int r1 = HexDigit(hex[0]);
    const int r2 = HexDigit(hex[1]);
    const int g1 = HexDigit(hex[2]);
    const int g2 = HexDigit(hex[3]);
    const int b1 = HexDigit(hex[4]);
    const int b2 = HexDigit(hex[5]);
    if (r1 < 0 || r2 < 0 || g1 < 0 || g2 < 0 || b1 < 0 || b2 < 0) {
        return fallback;
    }
    return ColorRgba{
        static_cast<uint8_t>((r1 << 4) | r2),
        static_cast<uint8_t>((g1 << 4) | g2),
        static_cast<uint8_t>((b1 << 4) | b2),
        0xFF,
    };
}

std::string ColorRgba::ToHex() const {
    char buf[8]{};
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", r, g, b);
    return std::string(buf);
}

bool ColorRgba::operator==(const ColorRgba& other) const noexcept {
    return r == other.r && g == other.g && b == other.b && a == other.a;
}

void UndoRedoStack::Push(AnnotationItem item) {
    _items.push_back(std::move(item));
    _redo.clear();
}

bool UndoRedoStack::Undo() {
    if (_items.empty()) {
        return false;
    }
    _redo.push_back(std::move(_items.back()));
    _items.pop_back();
    return true;
}

bool UndoRedoStack::Redo() {
    if (_redo.empty()) {
        return false;
    }
    _items.push_back(std::move(_redo.back()));
    _redo.pop_back();
    return true;
}

void UndoRedoStack::Clear() noexcept {
    _items.clear();
    _redo.clear();
}

} // namespace swiftshot
