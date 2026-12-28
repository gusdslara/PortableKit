// Renderer helpers that need no GPU.

#include "gpu/screen_clear.hpp"
#include "gpu/triangle_indices.hpp"
#include "gpu/texture_decode.hpp"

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
    test_screen_clears();
    test_framebuffer_palettes();
    std::cout << (failures ? "FAIL" : "PASS") << ": render helpers (" << failures << " failures)\n";
    return failures ? 1 : 0;
}
