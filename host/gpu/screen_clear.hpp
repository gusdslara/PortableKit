#pragma once

#include "ge_state.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace portablekit::gpu {

inline constexpr std::uint32_t kPspWidth = 480u;
inline constexpr std::uint32_t kPspHeight = 272u;

// A clear can be one rectangle or a row of full-height strips. Only extend
// the covered part of the screen when the next strip meets it. A bounding
// box alone would miss gaps where the previous 3D picture can still show.
inline bool clears_screen(const DrawCall &call) {
    if (!call.clear_mode || !call.through || call.primitive != PrimitiveType::Sprites ||
        !call.indices.empty() || call.viewport.scissor_x1 != 0u || call.viewport.scissor_y1 != 0u ||
        call.viewport.scissor_x2 < kPspWidth - 1u || call.viewport.scissor_y2 < kPspHeight - 1u)
        return false;
    float covered = 0.0f;
    for (std::size_t i = 0; i + 1u < call.vertices.size(); i += 2u) {
        const auto &a = call.vertices[i].position;
        const auto &b = call.vertices[i + 1u].position;
        const auto [left, right] = std::minmax(a[0], b[0]);
        const auto [top, bottom] = std::minmax(a[1], b[1]);
        if (left <= covered && top <= 0.0f && bottom >= kPspHeight) {
            covered = std::max(covered, right);
            if (covered >= kPspWidth) return true;
        }
    }
    return false;
}

} // namespace portablekit::gpu
