#include "core/Geometry.hpp"

#include <algorithm>

namespace swiftshot {

IntRect IntRect::FromPoints(int x1, int y1, int x2, int y2) noexcept {
    const int minX = std::min(x1, x2);
    const int minY = std::min(y1, y2);
    const int maxX = std::max(x1, x2);
    const int maxY = std::max(y1, y2);
    return IntRect{minX, minY, maxX - minX, maxY - minY};
}

IntRect IntRect::Intersect(const IntRect& other) const noexcept {
    const int left = std::max(x, other.x);
    const int top = std::max(y, other.y);
    const int r = std::min(right(), other.right());
    const int b = std::min(bottom(), other.bottom());
    if (r <= left || b <= top) {
        return IntRect{};
    }
    return IntRect{left, top, r - left, b - top};
}

bool IntRect::Contains(int px, int py) const noexcept {
    return !empty() && px >= x && px < right() && py >= y && py < bottom();
}

bool IntRect::operator==(const IntRect& other) const noexcept {
    return x == other.x && y == other.y && width == other.width && height == other.height;
}

IntRect ScreenCoordinateMapper::SelectionToBufferRect(
    const IntRect& selection,
    const IntRect& virtualBounds) noexcept {
    const IntRect clipped = selection.Intersect(virtualBounds);
    if (clipped.empty()) {
        return IntRect{};
    }
    return IntRect{
        clipped.x - virtualBounds.x,
        clipped.y - virtualBounds.y,
        clipped.width,
        clipped.height,
    };
}

} // namespace swiftshot
