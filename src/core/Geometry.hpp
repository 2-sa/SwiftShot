#pragma once

namespace swiftshot {

struct IntRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    int right() const noexcept { return x + width; }
    int bottom() const noexcept { return y + height; }
    bool empty() const noexcept { return width <= 0 || height <= 0; }

    static IntRect FromPoints(int x1, int y1, int x2, int y2) noexcept;
    IntRect Intersect(const IntRect& other) const noexcept;
    bool Contains(int px, int py) const noexcept;
    bool operator==(const IntRect& other) const noexcept;
};

class ScreenCoordinateMapper {
public:
    static IntRect SelectionToBufferRect(const IntRect& selection, const IntRect& virtualBounds) noexcept;
};

} // namespace swiftshot
