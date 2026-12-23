#include "core/ToolbarPositioner.hpp"

#include <algorithm>

namespace swiftshot {

namespace {
int ClampCoord(int value, int minVal, int maxVal) noexcept {
    if (maxVal < minVal) {
        return minVal;
    }
    return std::clamp(value, minVal, maxVal);
}
} // namespace

ToolbarLayout ToolbarPositioner::Compute(
    const IntRect& selection,
    const IntRect& monitorBounds,
    int hWidth,
    int hHeight,
    int vWidth,
    int vHeight) noexcept {
    ToolbarLayout layout;

    // Horizontal bar: default below selection, right-aligned.
    int hx = selection.right() - hWidth;
    int hy = selection.bottom() + Gap;
    if (hy + hHeight > monitorBounds.bottom()) {
        if (selection.y - Gap - hHeight >= monitorBounds.y) {
            hy = selection.y - Gap - hHeight;
        } else {
            hy = monitorBounds.bottom() - hHeight - Gap;
        }
    }
    hx = ClampCoord(hx, monitorBounds.x + Gap, monitorBounds.right() - hWidth - Gap);
    hy = ClampCoord(hy, monitorBounds.y + Gap, monitorBounds.bottom() - hHeight - Gap);
    layout.horizontalRect = IntRect{hx, hy, hWidth, hHeight};

    // Vertical bar: default to the right of selection, bottom-aligned with selection bottom.
    int vx = selection.right() + Gap;
    int vy = selection.bottom() - vHeight;
    if (vx + vWidth > monitorBounds.right()) {
        if (selection.x - Gap - vWidth >= monitorBounds.x) {
            vx = selection.x - Gap - vWidth;
        } else {
            vx = monitorBounds.right() - vWidth - Gap;
        }
    }
    vx = ClampCoord(vx, monitorBounds.x + Gap, monitorBounds.right() - vWidth - Gap);
    vy = ClampCoord(vy, monitorBounds.y + Gap, monitorBounds.bottom() - vHeight - Gap);
    layout.verticalRect = IntRect{vx, vy, vWidth, vHeight};

    return layout;
}

IntRect ToolbarPositioner::ComputeTrayMenuRect(
    int cursorX,
    int cursorY,
    const IntRect& workArea,
    TaskbarEdge edge,
    int menuW,
    int menuH,
    int gap) noexcept {
    int x = cursorX;
    int y = cursorY;

    switch (edge) {
        case TaskbarEdge::Right:
            x = workArea.right() - menuW - gap;
            y = cursorY - menuH / 2;
            break;
        case TaskbarEdge::Left:
            x = workArea.x + gap;
            y = cursorY - menuH / 2;
            break;
        case TaskbarEdge::Bottom:
            x = cursorX - menuW / 2;
            y = workArea.bottom() - menuH - gap;
            break;
        case TaskbarEdge::Top:
            x = cursorX - menuW / 2;
            y = workArea.y + gap;
            break;
        case TaskbarEdge::Unknown:
        default:
            x = cursorX - menuW;
            y = cursorY - menuH;
            break;
    }

    x = ClampCoord(x, workArea.x + gap, workArea.right() - menuW - gap);
    y = ClampCoord(y, workArea.y + gap, workArea.bottom() - menuH - gap);
    return IntRect{x, y, menuW, menuH};
}

} // namespace swiftshot
