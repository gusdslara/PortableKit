#pragma once

#include <algorithm>
#include <cmath>

namespace portablekit::ui {

inline float interface_font_size(float height, float display_scale, bool compact) {
    const float automatic = std::clamp(std::round(height * 0.034f), 16.0f, 72.0f);
    if (!compact) return automatic;
    // Never enlarge a small window. SDL returns zero if display scale is unavailable.
    const float desktop = std::round(20.0f * (display_scale > 0.0f ? display_scale : 1.0f));
    return std::min(automatic, std::clamp(desktop, 16.0f, 72.0f));
}

} // namespace portablekit::ui
