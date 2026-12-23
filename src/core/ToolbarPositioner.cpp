#include "core/ToolbarPositioner.hpp"

#include <algorithm>

namespace snapzero {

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
        // Flip above selection if possible, otherwise tuck inside bottom edge.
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

} // namespace snapzero
