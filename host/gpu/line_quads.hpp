#pragma once

#include "frame_interpolation.hpp"

#include <array>
#include <cmath>
#include <cstddef>

namespace portablekit::gpu {

// Expand each line into a quad one PSP pixel wide. Keep the corners in
// object space so the usual vertex shader, depth test and clipping apply.
template <class VertexAt, class Emit>
void expand_lines(const DrawCall &call, std::size_t count, float width, float height,
                  const VertexAt &vertex_at, const Emit &emit) {
    interpolation::Matrix clip{}, object{};
    if (!call.through) {
        const auto eye = interpolation::multiply(call.view, call.world);
        clip = interpolation::multiply(call.projection, eye);
        const auto &vp = call.viewport;
        const bool viewport = vp.x_scale != 0.0f && vp.y_scale != 0.0f;
        const float sx = viewport ? vp.x_scale : width * 0.5f;
        const float sy = viewport ? vp.y_scale : height * 0.5f;

        // Invert the map to pixel-scaled clip x,y and eye depth. Its first
        // two inverse columns move a point across the screen at fixed depth.
        auto plane = eye;
        for (std::size_t i = 0; i < 16; i += 4) {
            clip[i] *= sx;
            clip[i + 1] *= sy;
            plane[i] = clip[i];
            plane[i + 1] = clip[i + 1];
        }
        if (!interpolation::affine_inverse(plane, object)) return;
    }
    const auto project = [&](const Vertex &v) -> std::array<float, 3> {
        const auto &p = v.position;
        if (call.through) return {p[0], p[1], 1.0f};
        const auto row = [&](std::size_t r) {
            return clip[r] * p[0] + clip[4 + r] * p[1] + clip[8 + r] * p[2] + clip[12 + r];
        };
        return {row(0), row(1), row(3)};
    };
    const std::size_t step = call.primitive == PrimitiveType::Lines ? 2u : 1u;
    for (std::size_t i = 0; i + 1u < count; i += step) {
        const Vertex &a = vertex_at(i);
        const Vertex &b = vertex_at(i + 1u);
        const auto [ax, ay, aw] = project(a);
        const auto [bx, by, bw] = project(b);
        if (aw <= 0.0f && bw <= 0.0f) continue;
        // The projected direction without dividing by w, even when a
        // segment crosses the eye plane. Vulkan clips the triangles.
        const float dx = bx * aw - ax * bw, dy = by * aw - ay * bw;
        const float length = std::hypot(dx, dy);
        if (length == 0.0f || !std::isfinite(length)) continue;
        const float nx = -dy / length * 0.5f, ny = dx / length * 0.5f;
        std::array<float, 3> offset{nx, ny, 0.0f};
        if (!call.through) {
            for (std::size_t j = 0; j < 3; ++j) offset[j] = object[j] * nx + object[4 + j] * ny;
        }
        const auto corner = [&](Vertex v, float w) {
            for (std::size_t j = 0; j < 3; ++j) v.position[j] += w * offset[j];
            return v;
        };
        const Vertex a0 = corner(a, aw), a1 = corner(a, -aw), b0 = corner(b, bw), b1 = corner(b, -bw);
        emit(a0);
        emit(b0);
        emit(a1);
        emit(a1);
        emit(b0);
        emit(b1);
    }
}

} // namespace portablekit::gpu
