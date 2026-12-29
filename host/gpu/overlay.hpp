#pragma once

#include <optional>

namespace portablekit::gpu {

struct ScreenX {
    float scale;
    float offset{};

    float pixel(float x) const { return offset + x * scale; }
};

// Match the vertical scale about a common point in the game's screen
// coordinates. At that point the widened view and overlay still agree.
// The same 1% tolerance as the flat picture leaves 16:9 alone.
inline ScreenX overlay_x(float scale_x, float scale_y, std::optional<float> anchor) {
    if (!anchor || scale_x <= scale_y * 1.01f) return {scale_x};
    return {scale_y, *anchor * (scale_x - scale_y)};
}

} // namespace portablekit::gpu
