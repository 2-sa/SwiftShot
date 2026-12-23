#pragma once

#include "core/Geometry.hpp"

namespace swiftshot {

enum class TaskbarEdge {
    Bottom,
    Top,
    Left,
    Right,
    Unknown,
};

struct ToolbarLayout {
    IntRect horizontalRect;
    IntRect verticalRect;
};

class ToolbarPositioner {
public:
    static constexpr int Gap = 6;

    static ToolbarLayout Compute(
        const IntRect& selection,
        const IntRect& monitorBounds,
        int hWidth,
        int hHeight,
        int vWidth,
        int vHeight) noexcept;

    static IntRect ComputeTrayMenuRect(
        int cursorX,
        int cursorY,
        const IntRect& workArea,
        TaskbarEdge edge,
        int menuW,
        int menuH,
        int gap = 6) noexcept;
};

} // namespace swiftshot
