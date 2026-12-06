// Grains drawn as discs facing the camera (slash/scene3d/grains.hpp).
#include "slash/scene3d/grains.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace slash::scene3d {

namespace {

std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(std::floor((std::clamp(value, 0.0F, 1.0F) * 255.0F) + 0.5F));
}

Vec3f cross3(Vec3f a, Vec3f b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

Vec3f unit3(Vec3f v, Vec3f fallback) {
    const float n = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    return n > 1e-9F ? v * (1.0F / n) : fallback;
}

std::array<std::uint8_t, 4> bytes_of(Vec4 c) {
    return {to_byte(c.x), to_byte(c.y), to_byte(c.z), to_byte(c.w)};
}

} // namespace

void grain_quads(const world::GrainsRecipe& recipe, const world::Grains& grains, Vec3f right,
                 Vec3f up, Vec3f shift, std::vector<render::Vertex3D>& vertices,
                 std::vector<std::uint32_t>& indices) {
    vertices.clear();
    indices.clear();
    const Vec3f facing = cross3(right, up);
    constexpr std::array<std::array<float, 2>, 4> kCorners{
        {{-1.0F, -1.0F}, {1.0F, -1.0F}, {1.0F, 1.0F}, {-1.0F, 1.0F}}};
    std::vector<std::array<std::uint8_t, 4>> colors(grains.size());
    for (std::size_t i = 0; i < grains.size(); ++i) {
        colors[i] = bytes_of(world::grain_color(recipe, grains, i));
    }
    std::vector<world::GrainDrawPoint> points;
    world::grain_draw_points(recipe, grains, points);
    vertices.reserve(points.size() * 4);
    indices.reserve(points.size() * 6);
    for (const world::GrainDrawPoint& point : points) {
        const std::array<std::uint8_t, 4>& rgba = colors[point.grain];
        if (rgba[3] == 0) {
            continue;
        }
        const float half = point.size * 0.5F;
        const Vec3f middle = point.position + shift;
        const auto first = static_cast<std::uint32_t>(vertices.size());
        for (const auto& [cx, cy] : kCorners) {
            render::Vertex3D vertex;
            const Vec3f at = middle + (right * (cx * half)) + (up * (cy * half));
            vertex.position = {at.x, at.y, at.z};
            // A bulge: out along the corner as much as toward the viewer.
            const Vec3f normal = unit3(facing + (((right * cx) + (up * cy)) * 0.7F), facing);
            vertex.normal = {normal.x, normal.y, normal.z};
            vertex.tangent = {right.x, right.y, right.z, 1.0F};
            vertex.uv = {(cx + 1.0F) * 0.5F, (1.0F - cy) * 0.5F};
            vertex.rgba = rgba;
            vertices.push_back(vertex);
        }
        indices.insert(indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
    }
    std::vector<world::GrainStrand> strands;
    world::grain_strands(recipe, grains, strands);
    for (const world::GrainStrand& strand : strands) {
        const std::array<std::uint8_t, 4>& rgba = colors[strand.grain];
        if (rgba[3] == 0) {
            continue;
        }
        const Vec3f along = strand.b - strand.a;
        const Vec3f side = unit3(cross3(along, facing), right) * (strand.width * 0.5F);
        const auto first = static_cast<std::uint32_t>(vertices.size());
        // The disc's solid middle, so the whole strip is opaque.
        for (const Vec3f& at :
             {strand.a - side, strand.a + side, strand.b + side, strand.b - side}) {
            render::Vertex3D vertex;
            const Vec3f p = at + shift;
            vertex.position = {p.x, p.y, p.z};
            vertex.normal = {facing.x, facing.y, facing.z};
            vertex.tangent = {right.x, right.y, right.z, 1.0F};
            vertex.uv = {0.5F, 0.5F};
            vertex.rgba = rgba;
            vertices.push_back(vertex);
        }
        indices.insert(indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
    }
}

} // namespace slash::scene3d
