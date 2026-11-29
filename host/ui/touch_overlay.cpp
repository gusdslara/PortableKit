#include "ui/touch_overlay.hpp"

#include "profile.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace portablekit::ui {
namespace {

using input::touch::Circle;
using input::touch::Control;
using input::touch::Glyph;

struct IconLine {
    const float *points;  // x, y pairs on a 24x24 grid
    int count;
    bool closed;
};
struct IconShape {
    const IconLine *lines;
    int count;
};
#include "ui/touch_icons.inc"
static_assert(std::size(kIconShapes) == static_cast<std::size_t>(Glyph::Count), "one shape per glyph");

ImU32 colour(int r, int g, int b, float alpha) {
    return IM_COL32(r, g, b, static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
}

// The PSP's symbols drawn as shapes, so no font has to carry them.
void draw_symbol(ImDrawList *list, Control control, ImVec2 c, float r, ImU32 ink, float thickness) {
    const float s = r * 0.5f;
    switch (control) {
    case Control::Triangle:
        list->AddTriangle({c.x, c.y - s}, {c.x + s * 0.95f, c.y + s * 0.65f}, {c.x - s * 0.95f, c.y + s * 0.65f}, ink,
                          thickness);
        break;
    case Control::Circle: list->AddCircle(c, s * 0.9f, ink, 0, thickness); break;
    case Control::Cross:
        list->AddLine({c.x - s * 0.8f, c.y - s * 0.8f}, {c.x + s * 0.8f, c.y + s * 0.8f}, ink, thickness);
        list->AddLine({c.x + s * 0.8f, c.y - s * 0.8f}, {c.x - s * 0.8f, c.y + s * 0.8f}, ink, thickness);
        break;
    case Control::Square:
        list->AddRect({c.x - s * 0.75f, c.y - s * 0.75f}, {c.x + s * 0.75f, c.y + s * 0.75f}, ink, 0.0f, 0, thickness);
        break;
    case Control::Menu:
        for (int i = -1; i <= 1; ++i)
            list->AddLine({c.x - s * 0.9f, c.y + i * s * 0.6f}, {c.x + s * 0.9f, c.y + i * s * 0.6f}, ink, thickness);
        break;
    default: break;
    }
}

// An icon `size` pixels across centred on `c`, in Lucide's stroke: 2 of 24,
// round ends. ImGui joins lines with mitres, so each point gets a dot to
// round the ends and the sharp turns.
void draw_icon(ImDrawList *list, Glyph glyph, ImVec2 c, float size, ImU32 ink) {
    const IconShape &shape = kIconShapes[static_cast<std::size_t>(glyph)];
    const float scale = size / 24.0f;
    const float thickness = std::max(1.2f, 2.0f * scale);
    std::array<ImVec2, 128> points{};
    for (int i = 0; i < shape.count; ++i) {
        const IconLine &line = shape.lines[i];
        const int count = std::min(line.count, static_cast<int>(points.size()));
        for (int k = 0; k < count; ++k)
            points[static_cast<std::size_t>(k)] = {c.x + (line.points[2 * k] - 12.0f) * scale,
                                                   c.y + (line.points[2 * k + 1] - 12.0f) * scale};
        list->AddPolyline(points.data(), count, ink, line.closed ? ImDrawFlags_Closed : ImDrawFlags_None, thickness);
        if (!line.closed) {
            list->AddCircleFilled(points[0], thickness * 0.5f, ink, 8);
            list->AddCircleFilled(points[static_cast<std::size_t>(count - 1)], thickness * 0.5f, ink, 8);
        }
    }
}

const char *label(Control control) {
    switch (control) {
    case Control::L: return "L";
    case Control::R: return "R";
    case Control::Start: return "START";
    case Control::Select: return "SELECT";
    default: return nullptr;
    }
}

void draw_text(ImDrawList *list, ImVec2 centre, float size, ImU32 ink, ImU32 shadow, const char *text) {
    ImFont *font = ImGui::GetFont();
    const ImVec2 extent = font->CalcTextSizeA(size, 1e9f, 0.0f, text);
    const ImVec2 at{centre.x - extent.x * 0.5f, centre.y - extent.y * 0.5f};
    const float offset = std::max(1.0f, size * 0.06f);
    list->AddText(font, size, {at.x + offset, at.y + offset}, shadow, text);
    list->AddText(font, size, at, ink, text);
}

} // namespace

void draw_touch_controls(const input::touch::Controls &controls, float opacity) {
    ImDrawList *list = ImGui::GetBackgroundDrawList();
    const input::touch::Layout &layout = controls.layout();
    const float base = std::clamp(opacity, 0.1f, 1.0f);
    input::touch::Glyphs glyphs;
    glyphs.fill(Glyph::Symbol);
    if (portablekit::game().touch_glyphs != nullptr) portablekit::game().touch_glyphs(glyphs);
    // As the MGS1 Wear OS port draws them: no disc behind a button, only a
    // faint ring for where the thumb lands, the icon of what the button does
    // and the PSP symbol small at its corner in the symbol's colour. A soft
    // shadow keeps both readable on any picture. Held, the ring and the icon
    // brighten.
    const int symbol_rgb[4][3] = {{46, 213, 115}, {255, 71, 87}, {91, 134, 229}, {243, 104, 224}};
    const ImU32 shadow = colour(0, 0, 0, base * 0.55f);
    for (std::size_t i = 0; i < input::touch::kControls; ++i) {
        const auto control = static_cast<Control>(i);
        if (control == Control::Menu && !layout.menu_shown) continue;
        const Circle &circle = layout.controls[i];
        if (!(circle.radius > 0.0f)) continue;
        const ImVec2 c{circle.centre.x, circle.centre.y};
        const float r = circle.radius;
        const bool held = controls.held(control);
        const float ring = std::max(1.0f, r * 0.045f);
        list->AddCircle(c, r, colour(255, 255, 255, base * (held ? 0.75f : 0.3f)), 0, held ? ring * 1.8f : ring);
        const ImU32 ink = colour(255, 255, 255, held ? 1.0f : base * 0.95f);
        const Glyph glyph = glyphs[i];
        const bool face = i < 4u;
        if (glyph != Glyph::Symbol && static_cast<std::size_t>(glyph) < static_cast<std::size_t>(Glyph::Count)) {
            const float size = r * (face ? 1.05f : 1.0f);
            draw_icon(list, glyph, {c.x + 1.0f, c.y + 1.0f}, size, shadow);
            draw_icon(list, glyph, c, size, ink);
            // The PSP button, small at the lower right of the ring.
            const ImVec2 corner{c.x + r * 0.72f, c.y + r * 0.72f};
            if (face) {
                const int *rgb = symbol_rgb[i];
                const ImU32 tint = colour(rgb[0], rgb[1], rgb[2], held ? 1.0f : base);
                const float symbol = r * 0.5f;
                const float stroke = std::max(1.2f, symbol * 0.14f);
                draw_symbol(list, control, {corner.x + 0.8f, corner.y + 0.8f}, symbol, shadow, stroke * 1.5f);
                draw_symbol(list, control, corner, symbol, tint, stroke);
            } else if (const char *text = label(control)) {
                const bool letter = text[1] == '\0';
                draw_text(list, letter ? corner : ImVec2{c.x, c.y + r * 1.32f}, r * (letter ? 0.5f : 0.36f),
                          colour(255, 255, 255, base * 0.85f), shadow, text);
            }
            continue;
        }
        // No icon from the game: the PSP symbol or name alone, large, in its colour.
        ImU32 tint = ink;
        if (face) tint = colour(symbol_rgb[i][0], symbol_rgb[i][1], symbol_rgb[i][2], base);
        else if (control == Control::L) tint = colour(64, 158, 255, base);
        else if (control == Control::R) tint = colour(255, 75, 75, base);
        if (held) tint = colour(255, 255, 255, 1.0f);
        if (const char *text = label(control)) {
            draw_text(list, c, r * (text[1] == '\0' ? 1.0f : 0.42f), tint, shadow, text);
        } else {
            const float stroke = std::max(1.5f, r * 0.09f) * (held ? 1.7f : 1.35f);
            draw_symbol(list, control, {c.x + stroke * 0.4f, c.y + stroke * 0.6f}, r, shadow, stroke * 1.6f);
            draw_symbol(list, control, c, r, tint, stroke);
        }
    }
    // A watch's menu: a short handle on the bottom rim, swiped up.
    if (layout.round && layout.swipe_from > 0.0f) {
        const float radius = std::min(layout.width, layout.height) * 0.5f;
        const float y = layout.height * 0.5f + radius * 0.93f;
        const float half = radius * 0.08f;
        list->AddLine({layout.width * 0.5f - half, y}, {layout.width * 0.5f + half, y},
                      colour(255, 255, 255, base * 0.45f), std::max(2.0f, radius * 0.022f));
    }
    // The D-pad: four arms in outline, each lit while held.
    if (layout.dpad_shown) {
        const ImVec2 c{layout.dpad.centre.x, layout.dpad.centre.y};
        const float reach = layout.dpad.radius;
        const float half = reach * 0.31f;
        const float thickness = std::max(1.0f, reach * 0.03f);
        const std::uint16_t held = controls.dpad_held();
        struct Arm {
            std::uint16_t bit;
            float dx, dy;
        };
        const Arm arms[] = {{0x10u, 0.0f, -1.0f}, {0x20u, 1.0f, 0.0f}, {0x40u, 0.0f, 1.0f}, {0x80u, -1.0f, 0.0f}};
        for (const Arm &arm : arms) {
            const bool on = (held & arm.bit) != 0u;
            const ImVec2 a{c.x + (arm.dx != 0.0f ? arm.dx * half : -half), c.y + (arm.dy != 0.0f ? arm.dy * half : -half)};
            const ImVec2 b{c.x + (arm.dx != 0.0f ? arm.dx * reach : half), c.y + (arm.dy != 0.0f ? arm.dy * reach : half)};
            const ImVec2 low{std::min(a.x, b.x), std::min(a.y, b.y)};
            const ImVec2 high{std::max(a.x, b.x), std::max(a.y, b.y)};
            list->AddRect(low, high, colour(255, 255, 255, base * (on ? 0.8f : 0.3f)), half * 0.3f, 0,
                          on ? thickness * 1.8f : thickness);
            // A chevron pointing out along the arm.
            const float t = reach * 0.62f;
            const float w = half * 0.45f;
            const ImVec2 tip{c.x + arm.dx * (t + w * 0.5f), c.y + arm.dy * (t + w * 0.5f)};
            const ImVec2 side1{c.x + arm.dx * (t - w * 0.5f) - arm.dy * w, c.y + arm.dy * (t - w * 0.5f) + arm.dx * w};
            const ImVec2 side2{c.x + arm.dx * (t - w * 0.5f) + arm.dy * w, c.y + arm.dy * (t - w * 0.5f) - arm.dx * w};
            const ImVec2 chevron[] = {side1, tip, side2};
            list->AddPolyline(chevron, 3, colour(255, 255, 255, on ? 1.0f : base * 0.9f), ImDrawFlags_None,
                              std::max(1.2f, thickness * 1.6f));
        }
    }
    // The floating stick while the thumb is down: a ring where it landed and
    // the knob, both outlines like the buttons.
    const input::touch::Stick &stick = controls.stick_state();
    if (stick.active) {
        const ImVec2 origin{stick.origin.x, stick.origin.y};
        const float ring = std::max(1.0f, layout.stick_radius * 0.03f);
        list->AddCircle(origin, layout.stick_radius, colour(255, 255, 255, base * 0.35f), 0, ring);
        const input::touch::Point push = controls.stick();
        const ImVec2 knob{origin.x + push.x * layout.stick_radius, origin.y + push.y * layout.stick_radius};
        list->AddCircle(knob, layout.stick_radius * 0.42f, colour(255, 255, 255, base * 0.8f), 0, ring * 1.6f);
    }
}

} // namespace portablekit::ui
