#include "core/Annotations.hpp"

#include <algorithm>
#include <cmath>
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

ColorRgba ColorRgba::FromHsv(float h, float s, float v, uint8_t a) noexcept {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);

    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;

    float rf = 0.0f, gf = 0.0f, bf = 0.0f;
    if (h < 60.0f)       { rf = c; gf = x; bf = 0.0f; }
    else if (h < 120.0f) { rf = x; gf = c; bf = 0.0f; }
    else if (h < 180.0f) { rf = 0.0f; gf = c; bf = x; }
    else if (h < 240.0f) { rf = 0.0f; gf = x; bf = c; }
    else if (h < 300.0f) { rf = x; gf = 0.0f; bf = c; }
    else                 { rf = c; gf = 0.0f; bf = x; }

    auto toByte = [](float val) noexcept -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(val * 255.0f)), 0, 255));
    };
    return ColorRgba{toByte(rf + m), toByte(gf + m), toByte(bf + m), a};
}

ColorHsv ColorRgba::ToHsv() const noexcept {
    const float rf = static_cast<float>(r) / 255.0f;
    const float gf = static_cast<float>(g) / 255.0f;
    const float bf = static_cast<float>(b) / 255.0f;
    const float maxC = std::max({rf, gf, bf});
    const float minC = std::min({rf, gf, bf});
    const float delta = maxC - minC;

    ColorHsv out{};
    out.v = maxC;
    out.s = (maxC > 0.0f) ? (delta / maxC) : 0.0f;

    if (delta <= 1e-6f) {
        out.h = 0.0f;
    } else if (maxC == rf) {
        out.h = 60.0f * std::fmod(((gf - bf) / delta), 6.0f);
    } else if (maxC == gf) {
        out.h = 60.0f * (((bf - rf) / delta) + 2.0f);
    } else {
        out.h = 60.0f * (((rf - gf) / delta) + 4.0f);
    }
    if (out.h < 0.0f) out.h += 360.0f;
    return out;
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
    if (item.id == 0) {
        item.id = ++_nextId;
    }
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
