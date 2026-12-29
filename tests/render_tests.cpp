// Renderer helpers that need no GPU.

#include "gpu/line_quads.hpp"
#include "gpu/overlay.hpp"
#include "gpu/screen_clear.hpp"
#include "gpu/triangle_indices.hpp"
#include "gpu/texture_decode.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

namespace {

using portablekit::gpu::PrimitiveType;

int failures{};

void expect(bool condition, const char *what) {
    if (condition) return;
    ++failures;
    std::cout << "FAIL: " << what << "\n";
}

// The renderer's expansion as it was written before the index lists, kept
// here as the reference: which decoded vertex lands at each output position.
std::vector<std::uint16_t> reference(PrimitiveType primitive, std::size_t count,
                                     const std::vector<std::uint16_t> &indices, std::size_t vertex_count) {
    std::vector<std::uint16_t> out;
    const auto vertex_at = [&](std::size_t index) -> std::uint16_t {
        if (!indices.empty()) {
            const std::size_t mapped = indices[index];
            return static_cast<std::uint16_t>(std::min(mapped, vertex_count - 1u));
        }
        return static_cast<std::uint16_t>(std::min(index, vertex_count - 1u));
    };
    switch (primitive) {
    case PrimitiveType::Triangles:
        for (std::size_t i = 0; i + 2u < count; i += 3u) {
            out.push_back(vertex_at(i));
            out.push_back(vertex_at(i + 1u));
            out.push_back(vertex_at(i + 2u));
        }
        break;
    case PrimitiveType::TriangleStrip:
        for (std::size_t i = 0; i + 2u < count; ++i) {
            const bool odd = (i & 1u) != 0u;
            out.push_back(vertex_at(i));
            out.push_back(vertex_at(odd ? i + 2u : i + 1u));
            out.push_back(vertex_at(odd ? i + 1u : i + 2u));
        }
        break;
    case PrimitiveType::TriangleFan:
        for (std::size_t i = 1u; i + 1u < count; ++i) {
            out.push_back(vertex_at(0));
            out.push_back(vertex_at(i));
            out.push_back(vertex_at(i + 1u));
        }
        break;
    default: break;
    }
    return out;
}

void test_matches_expansion() {
    std::mt19937 random(92u);
    std::vector<std::uint16_t> out;
    for (const PrimitiveType primitive :
         {PrimitiveType::Triangles, PrimitiveType::TriangleStrip, PrimitiveType::TriangleFan}) {
        for (std::size_t count = 0; count < 40u; ++count) {
            for (int indexed = 0; indexed < 2; ++indexed) {
                for (int trial = 0; trial < 8; ++trial) {
                    std::size_t vertex_count = count;
                    std::vector<std::uint16_t> indices;
                    if (indexed != 0) {
                        // Indices past the decoded vertices are clamped, as
                        // the expansion clamps them.
                        vertex_count = 1u + random() % 24u;
                        for (std::size_t i = 0; i < count; ++i)
                            indices.push_back(static_cast<std::uint16_t>(random() % (vertex_count + 4u)));
                    }
                    if (vertex_count == 0u) continue;
                    expect(portablekit::gpu::triangle_indices(primitive, count, indices, vertex_count, out),
                           "triangle primitives are supported");
                    expect(out == reference(primitive, count, indices, vertex_count),
                           "index list matches the expansion");
                    expect(out.size() % 3u == 0u, "whole triangles");
                }
            }
        }
    }
}

void test_large_mesh() {
    // A strip over the whole 16-bit index range.
    const std::size_t count = 65536u;
    std::vector<std::uint16_t> out;
    expect(portablekit::gpu::triangle_indices(PrimitiveType::TriangleStrip, count, {}, count, out), "strip supported");
    expect(out == reference(PrimitiveType::TriangleStrip, count, {}, count), "large strip matches the expansion");
    expect(out.size() == (count - 2u) * 3u, "large strip triangle count");
}

void test_other_primitives() {
    std::vector<std::uint16_t> out{1u, 2u, 3u};
    for (const PrimitiveType primitive :
         {PrimitiveType::Points, PrimitiveType::Lines, PrimitiveType::LineStrip, PrimitiveType::Sprites}) {
        expect(!portablekit::gpu::triangle_indices(primitive, 4u, {}, 4u, out), "other primitives are refused");
        expect(out.empty(), "refused primitives leave no indices");
    }
}

void test_overlay_x() {
    using portablekit::gpu::overlay_x;
    // At 32:9 a 72x72 panel and its inclusive scissor keep their PSP width.
    const float sx = 1920.0f / 480.0f, sy = 540.0f / 272.0f;
    const auto centered = overlay_x(sx, sy, 240.0f);
    expect(centered.scale == sy && centered.pixel(240.0f) == 960.0f, "center the overlay at the vertical scale");
    expect(std::lround(centered.pixel(404.0f)) == 1286 && std::lround(centered.pixel(475.0f + 1.0f)) == 1429,
           "both edges of a panel follow its viewport");
    const auto mark = overlay_x(sx, sy, 372.0f);
    expect(mark.scale == sy && mark.pixel(372.0f) == 1488.0f, "keep a mark on its projected point");
    const auto full = overlay_x(sx, sy, std::nullopt);
    expect(full.pixel(0.0f) == 0.0f && full.pixel(480.0f) == 1920.0f, "unclassified layers fill the target");
    expect(overlay_x(1260.0f / 480.0f, sy, 240.0f).scale == sy, "fit at 21:9");
    for (float width : {864.0f, 960.0f, 962.0f}) {
        const auto plain = overlay_x(width / 480.0f, sy, 240.0f);
        expect(plain.offset == 0.0f && plain.scale == width / 480.0f, "leave narrow and near-PSP targets alone");
    }
}

void test_screen_clears() {
    using portablekit::gpu::clears_screen;
    portablekit::gpu::DrawCall call{};
    call.primitive = PrimitiveType::Sprites;
    call.clear_mode = call.through = true;
    call.clear_flags = 7u;
    const auto strip = [&](float left, float right) {
        call.vertices.emplace_back().position = {left, 0.0f};
        call.vertices.emplace_back().position = {right, 272.0f};
    };
    strip(480.0f, 0.0f);
    expect(clears_screen(call), "one full-screen rectangle with reversed x coordinates");
    call.vertices.clear();
    for (int x = 0; x < 512; x += 64) strip(x, x + 64);
    expect(clears_screen(call), "eight adjacent clear strips cover the display, including the final overshoot");
    const float edge = call.vertices[6].position[0];
    call.vertices[6].position[0] = edge + 1.0f;
    expect(!clears_screen(call), "a gap between clear strips keeps the old picture");
    call.vertices[6].position[0] = edge - 1.0f;
    expect(clears_screen(call), "overlapping strips still cover the screen");
    call.vertices[6].position[0] = edge;
    call.vertices[7].position[1] = 271.0f;
    expect(!clears_screen(call), "a short strip leaves the bottom row");
    call.vertices[7].position[1] = 272.0f;
    call.viewport.scissor_x2 = 478u;
    expect(!clears_screen(call), "the scissor clips a column");
    call.viewport.scissor_x2 = 479u;
    call.indices = {0, 1};
    expect(!clears_screen(call), "unused vertices of an indexed draw do not count");
    call.indices.clear();
    call.through = false;
    expect(!clears_screen(call), "transformed vertices are not screen coordinates");
    call.through = true;
    call.clear_mode = false;
    expect(!clears_screen(call), "an ordinary sprite draw cannot clear the view");
    call.clear_mode = true;
    call.vertices.resize(14u);
    expect(!clears_screen(call), "a partial clear leaves the right edge");
}

std::vector<portablekit::gpu::Vertex> lines(const portablekit::gpu::DrawCall &call) {
    using portablekit::gpu::Vertex;
    std::vector<Vertex> out;
    const auto at = [&](std::size_t i) -> const Vertex & { return call.vertices[i]; };
    portablekit::gpu::expand_lines(call, call.vertices.size(), 480, 272, at,
                                  [&](const Vertex &v) { out.push_back(v); });
    return out;
}

void test_lines() {
    using namespace portablekit::gpu;
    DrawCall call{};
    call.primitive = PrimitiveType::LineStrip;
    call.vertices.resize(3);
    call.vertices[0].position = {1, 1, -1, 1};
    call.vertices[1].position = {3, 0, 2, 1};
    call.vertices[2].position = {3, 1, 2, 1};
    call.vertices[0].color = 0x40123456u;
    call.vertices[1].texcoord = {0.25f, 0.75f};

    // A scaled model and a camera looking along +x. The projected endpoints
    // are (-120, -51) and (120, 0), at depths 4 and 8.
    call.world = {2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    call.view = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, -2, 1};
    call.projection = {2, 0, 0, 0, 0, 1.5f, 0, 0, 0, 0, -1, -1, 0, 0, -1, 0};
    call.viewport.x_scale = 240;
    call.viewport.y_scale = -136;
    const auto strip = lines(call);
    expect(strip.size() == 12, "a transformed strip joins consecutive vertices");
    if (strip.size() != 12) return;
    const auto check_end = [&](const Vertex &p, const Vertex &q, float x, float y, float w) {
        expect(2 * p.position[0] + 2 == w && 2 * q.position[0] + 2 == w, "line corners keep eye depth");
        const float px = 480 * p.position[2] / w, py = -204 * p.position[1] / w;
        const float qx = 480 * q.position[2] / w, qy = -204 * q.position[1] / w;
        expect(std::abs(px + qx - 2 * x) < 0.001f && std::abs(py + qy - 2 * y) < 0.001f,
               "the projected endpoint is centred between the corners");
        expect(std::abs(std::hypot(px - qx, py - qy) - 1) < 0.001f, "a line stays one PSP pixel wide");
        expect(std::abs(240 * (px - qx) + 51 * (py - qy)) < 0.01f, "width is perpendicular in screen space");
    };
    check_end(strip[0], strip[2], -120, -51, 4);
    check_end(strip[1], strip[5], 120, 0, 8);
    expect(strip[0].color == call.vertices[0].color && strip[3].color == strip[0].color &&
               strip[1].texcoord == call.vertices[1].texcoord && strip[5].texcoord == strip[1].texcoord,
           "each corner keeps its own endpoint's colour and texture coordinates");

    call.primitive = PrimitiveType::Lines;
    expect(lines(call).size() == 6, "a line list ignores an unpaired vertex");
    call.vertices[0].position[0] = -1;
    const auto crossing = lines(call);
    expect(crossing.size() == 6 && crossing[0].position == call.vertices[0].position,
           "an endpoint at w=0 stays finite for clipping");
    call.vertices[1] = call.vertices[0];
    expect(lines(call).empty(), "a line behind the eye is skipped");

    call.through = true;
    call.vertices[0].position = {0, 0, 10, 1};
    call.vertices[1].position = {3, 4, 20, 1};
    const auto flat = lines(call);
    expect(flat.size() == 6 && flat[0].position == std::array<float, 4>{-0.4f, 0.3f, 10, 1} &&
               flat[5].position == std::array<float, 4>{3.4f, 3.7f, 20, 1},
           "through lines still use half a screen pixel on each side");
    call.vertices[1] = call.vertices[0];
    expect(lines(call).empty(), "a zero-length line makes no triangles");
}

void test_framebuffer_palettes() {
    using portablekit::gpu::TextureFormat;
    using portablekit::gpu::TextureState;
    using portablekit::gpu::framebuffer_texture_flags;
    TextureState texture{};
    texture.format = TextureFormat::Clut16;
    texture.clut_shift = 5u;
    texture.clut_mask = 31u;
    expect(framebuffer_texture_flags(texture, 0u) == (9u | 5u << 6u | 31u << 11u),
           "16-bit framebuffer indices retain the CLUT's channel selection");
    expect(framebuffer_texture_flags(texture, 3u) == 0u, "16-bit indices cannot read a 32-bit target");
    texture.format = TextureFormat::Clut32;
    expect(framebuffer_texture_flags(texture, 0u) == 0u, "32-bit indices cannot read a 16-bit target");
    texture.clut_shift = 31u;
    texture.clut_mask = 255u;
    texture.clut_offset = 31u;
    const auto flags = framebuffer_texture_flags(texture, 3u);
    expect(static_cast<std::uint32_t>(static_cast<float>(flags)) == flags,
           "all palette flags survive the float push constant exactly");
    expect(((flags >> 4u) & 3u) == 3u && ((flags >> 6u) & 31u) == 31u &&
           ((flags >> 11u) & 255u) == 255u && ((flags >> 19u) & 31u) == 31u,
           "the shader can recover source format, shift, mask and palette bank");
    texture.swizzled = true;
    expect(framebuffer_texture_flags(texture, 3u) == 0u, "swizzled views still use the texture decoder");
    texture.swizzled = false;
    texture.format = TextureFormat::Clut8;
    expect(framebuffer_texture_flags(texture, 0u) == 0u, "byte-wide views do not masquerade as pixels");
    texture.format = TextureFormat::Rgba5551;
    expect(framebuffer_texture_flags(texture, 0u) == 1u && framebuffer_texture_flags(texture, 3u) == 0u,
           "direct-colour framebuffer matching keeps its existing pixel-size rule");
}

} // namespace

int main() {
    test_matches_expansion();
    test_large_mesh();
    test_other_primitives();
    test_overlay_x();
    test_screen_clears();
    test_lines();
    test_framebuffer_palettes();
    std::cout << (failures ? "FAIL" : "PASS") << ": render helpers (" << failures << " failures)\n";
    return failures ? 1 : 0;
}
