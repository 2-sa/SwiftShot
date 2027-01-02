#include "core/Annotations.hpp"

#include <algorithm>
#include <cmath>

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
    if (h < 0.0f || h >= 360.0f) {
        h -= std::floor(h / 360.0f) * 360.0f;
        if (h < 0.0f) h += 360.0f;
        if (h >= 360.0f) h = 0.0f;
    }
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);

    const float hf = h / 60.0f;
    const int sector = static_cast<int>(hf);
    const float f = hf - static_cast<float>(sector);
    const float p = v * (1.0f - s);
    const float q = v * (1.0f - s * f);
    const float t = v * (1.0f - s * (1.0f - f));

    float rf = 0.0f, gf = 0.0f, bf = 0.0f;
    switch (sector) {
        case 0: rf = v; gf = t; bf = p; break;
        case 1: rf = q; gf = v; bf = p; break;
        case 2: rf = p; gf = v; bf = t; break;
        case 3: rf = p; gf = q; bf = v; break;
        case 4: rf = t; gf = p; bf = v; break;
        default: rf = v; gf = p; bf = q; break;
    }

    auto toByte = [](float val) noexcept -> uint8_t {
        const float scaled = val * 255.0f + 0.5f;
        if (scaled <= 0.0f) return 0;
        if (scaled >= 255.0f) return 255;
        return static_cast<uint8_t>(scaled);
    };
    return ColorRgba{toByte(rf), toByte(gf), toByte(bf), a};
}

ColorHsv ColorRgba::ToHsv() const noexcept {
    constexpr float kInv255 = 1.0f / 255.0f;
    const float rf = static_cast<float>(r) * kInv255;
    const float gf = static_cast<float>(g) * kInv255;
    const float bf = static_cast<float>(b) * kInv255;
    const float maxC = std::max({rf, gf, bf});
    const float minC = std::min({rf, gf, bf});
    const float delta = maxC - minC;

    ColorHsv out{};
    out.v = maxC;
    out.s = (maxC > 0.0f) ? (delta / maxC) : 0.0f;

    if (delta <= 1e-6f) {
        out.h = 0.0f;
    } else if (maxC == rf) {
        out.h = 60.0f * ((gf - bf) / delta);
        if (out.h < 0.0f) out.h += 360.0f;
    } else if (maxC == gf) {
        out.h = 60.0f * (((bf - rf) / delta) + 2.0f);
    } else {
        out.h = 60.0f * (((rf - gf) / delta) + 4.0f);
    }
    return out;
}

std::string ColorRgba::ToHex() const {
    static constexpr char kHex[] = "0123456789ABCDEF";
    char buf[7];
    buf[0] = '#';
    buf[1] = kHex[r >> 4];
    buf[2] = kHex[r & 0x0F];
    buf[3] = kHex[g >> 4];
    buf[4] = kHex[g & 0x0F];
    buf[5] = kHex[b >> 4];
    buf[6] = kHex[b & 0x0F];
    return std::string(buf, 7);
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
