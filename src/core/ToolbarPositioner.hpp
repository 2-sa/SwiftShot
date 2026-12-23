#pragma once

#include "core/Geometry.hpp"

namespace snapzero {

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
};

} // namespace snapzero
