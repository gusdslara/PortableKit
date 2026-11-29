#pragma once

#include "input/touch_controls.hpp"

namespace portablekit::ui {

// Draws the on-screen touch controls over the game in the current ImGui frame,
// behind any window: faint rings at `opacity` with the icon of what each
// button does (GameProfile::touch_glyphs), brighter while held.
void draw_touch_controls(const input::touch::Controls &controls, float opacity);

} // namespace portablekit::ui
