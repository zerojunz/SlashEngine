#include "slash/scene3d/virtual_texture.hpp"

#include "slash/scene3d/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace slash::scene3d {
namespace {

using Color = std::array<float, 4>;

float srgb_to_linear(float c) {
    return c < 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
}

float linear_to_srgb(float c) {
    c = std::clamp(c, 0.0F, 1.0F);
    return c < 0.0031308F ? c * 12.92F : (1.055F * std::pow(c, 1.0F / 2.4F)) - 0.055F;
}

std::uint8_t byte(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

float smoothstep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
    return t * t * (3.0F - (2.0F * t));
}

// An image's texel, its channels from 0 to 1.
Color texel(const render::Image& image, std::int64_t x, std::int64_t y) {
    const std::size_t at =
        ((static_cast<std::size_t>(y) * image.width) + static_cast<std::size_t>(x)) * 4;
    return {static_cast<float>(image.pixels[at]) / 255.0F,
            static_cast<float>(image.pixels[at + 1]) / 255.0F,
            static_cast<float>(image.pixels[at + 2]) / 255.0F,
            static_cast<float>(image.pixels[at + 3]) / 255.0F};
}

// An image sampled bilinearly at uv, as a linear sampler does: wrapping when repeat, else clamped
// to its edge.
Color sample(const render::Image& image, float u, float v, bool repeat) {
    if (image.width == 0 || image.height == 0 ||
        image.pixels.size() < static_cast<std::size_t>(image.width) * image.height * 4) {
        return {1.0F, 1.0F, 1.0F, 1.0F};
    }
    const auto w = static_cast<std::int64_t>(image.width);
    const auto h = static_cast<std::int64_t>(image.height);
    const float x = (u * static_cast<float>(w)) - 0.5F;
    const float y = (v * static_cast<float>(h)) - 0.5F;
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const float tx = x - fx;
    const float ty = y - fy;
    const auto place = [&](std::int64_t i, std::int64_t size) {
        return repeat ? ((i % size) + size) % size : std::clamp<std::int64_t>(i, 0, size - 1);
    };
    const auto x0 = static_cast<std::int64_t>(fx);
    const auto y0 = static_cast<std::int64_t>(fy);
    const Color a = texel(image, place(x0, w), place(y0, h));
    const Color b = texel(image, place(x0 + 1, w), place(y0, h));
    const Color c = texel(image, place(x0, w), place(y0 + 1, h));
    const Color d = texel(image, place(x0 + 1, w), place(y0 + 1, h));
    Color out{};
    for (std::size_t i = 0; i < 4; ++i) {
        const float top = a.at(i) + ((b.at(i) - a.at(i)) * tx);
        const float bottom = c.at(i) + ((d.at(i) - c.at(i)) * tx);
        out.at(i) = top + ((bottom - top) * ty);
    }
    return out;
}

// The terrain's height at a point between cells, before its placement.
float height_at(const TerrainData& data, float x, float z) {
    const float fx = std::floor(x);
    const float fz = std::floor(z);
    const int ix = static_cast<int>(fx);
    const int iz = static_cast<int>(fz);
    const float tx = x - fx;
    const float tz = z - fz;
    const float top = data.height(ix, iz) + ((data.height(ix + 1, iz) - data.height(ix, iz)) * tx);
    const float bottom =
        data.height(ix, iz + 1) + ((data.height(ix + 1, iz + 1) - data.height(ix, iz + 1)) * tx);
    return top + ((bottom - top) * tz);
}

// The splat map's weights sharpened where one layer's bump stands above the others, as terrain
// shading's depth blending does.
std::array<float, 4> depth_blended(const std::array<float, 4>& splat,
                                   const std::array<float, 4>& bumps) {
    constexpr float kDh = 0.2F;
    std::array<float, 4> h{};
    for (std::size_t i = 0; i < 4; ++i) {
        h.at(i) = (bumps.at(i) + splat.at(i)) * smoothstep(0.0F, 0.05F, splat.at(i));
    }
    std::array<float, 4> d{};
    for (std::size_t i = 0; i < 4; ++i) {
        float highest = 0.0F;
        bool first = true;
        for (std::size_t j = 0; j < 4; ++j) {
            if (j != i) {
                highest = first ? h.at(j) : std::max(highest, h.at(j));
                first = false;
            }
        }
        d.at(i) = std::clamp(h.at(i) + kDh - highest, 0.0F, 1.0F);
    }
    return d;
}

// The ground at a texel: its color (linear), roughness and ground normal.
struct Ground {
    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float roughness = 1.0F;
    Vec3 normal{0.0F, 1.0F, 0.0F};
};

// A layer's normal_roughness texel as a ground normal: OpenGL style, its green along -z and
// blue along +y.
Vec3 unpack(const Color& nr) {
    return {(nr[0] * 2.0F) - 1.0F, (nr[2] * 2.0F) - 1.0F, -((nr[1] * 2.0F) - 1.0F)};
}

Ground terrain_ground(const VirtualGround& ground, float cx, float cz) {
    const TerrainData& data = *ground.data;
    const world::Terrain3D& terrain = *ground.terrain;
    const auto r = static_cast<float>(data.resolution);
    const float u = (cx + 0.5F) / r;
    const float v = (cz + 0.5F) / r;
    const Color splat =
        ground.data->splatmap ? sample(*data.splatmap, u, v, false) : Color{1.0F, 0.0F, 0.0F, 0.0F};
    const Color tint =
        ground.data->colormap ? sample(*data.colormap, u, v, false) : Color{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<std::array<float, 3>, 4> colors{};
    std::array<Color, 4> normals{};
    std::array<float, 4> bumps{};
    for (std::size_t i = 0; i < 4; ++i) {
        const bool has = i < terrain.textures.size();
        const float uv_scale = has ? terrain.textures[i].uv_scale : 20.0F;
        const float opacity = has ? terrain.textures[i].colormap_opacity : 1.0F;
        const float tiles = uv_scale != 0.0F ? r / uv_scale : 0.0F;
        const Color albedo_bump =
            ground.albedo_bump.at(i) ? sample(*ground.albedo_bump.at(i), u * tiles, v * tiles, true)
                                     : Color{1.0F, 1.0F, 1.0F, 1.0F};
        normals.at(i) = ground.normal_roughness.at(i)
                            ? sample(*ground.normal_roughness.at(i), u * tiles, v * tiles, true)
                            : Color{0.5F, 0.5F, 1.0F, 1.0F};
        for (std::size_t c = 0; c < 3; ++c) {
            colors.at(i).at(c) =
                srgb_to_linear(albedo_bump.at(c)) * (1.0F + ((tint.at(c) - 1.0F) * opacity));
        }
        bumps.at(i) = albedo_bump[3];
    }
    const std::array<float, 4> plain{splat[0], splat[1], splat[2], splat[3]};
    const std::array<float, 4> weights =
        terrain.depth_blending ? depth_blended(plain, bumps) : plain;
    const float sum = std::max(weights[0] + weights[1] + weights[2] + weights[3], 1.0e-6F);
    Ground out;
    out.color = {0.0F, 0.0F, 0.0F};
    out.roughness = 0.0F;
    out.normal = {};
    for (std::size_t i = 0; i < 4; ++i) {
        const float share = weights.at(i) / sum;
        for (std::size_t c = 0; c < 3; ++c) {
            out.color.at(c) += colors.at(i).at(c) * share;
        }
        out.roughness += normals.at(i)[3] * share;
        out.normal = out.normal + (unpack(normals.at(i)) * share);
    }
    return out;
}

// A decal over the ground at a point of the world, as decals draw: its albedo mixed in where its
// alpha says, faded toward its box's top and bottom, its roughness and normal with it.
void apply_decal(const VirtualDecal& decal, Vec3 point, Ground& ground) {
    const world::Decal& d = decal.decal;
    if (d.size.x <= 0.0F || d.size.y <= 0.0F || d.size.z <= 0.0F) {
        return;
    }
    const Vec3 local = decal.place.inverse().apply(point);
    const float x = (static_cast<float>(local.x) / d.size.x) + 0.5F;
    const float y = static_cast<float>(local.y) / (d.size.y * 0.5F);
    const float z = (static_cast<float>(local.z) / d.size.z) + 0.5F;
    if (x < 0.0F || y < -1.0F || z < 0.0F || x > 1.0F || y > 1.0F || z > 1.0F) {
        return;
    }
    const float power = y > 0.0F ? d.upper_fade : d.lower_fade;
    const float edge = 1.0F - std::abs(y);
    float fade = 1.0F;
    if (power != 0.0F) {
        fade = edge > 0.0F ? std::pow(edge, power) : 0.0F;
    }
    if (!decal.albedo) {
        return;
    }
    const Color albedo = sample(*decal.albedo, x, z, false);
    const std::array<float, 4> tint{srgb_to_linear(d.tint.x), srgb_to_linear(d.tint.y),
                                    srgb_to_linear(d.tint.z), d.tint.w};
    const float alpha = albedo[3] * tint[3] * fade;
    const float mix = alpha * d.albedo_mix;
    for (std::size_t c = 0; c < 3; ++c) {
        const float color = srgb_to_linear(albedo.at(c)) * tint.at(c);
        ground.color.at(c) += (color - ground.color.at(c)) * mix;
    }
    if (decal.orm) {
        const Color orm = sample(*decal.orm, x, z, false);
        ground.roughness += (orm[1] - ground.roughness) * alpha;
    }
    if (decal.normal) {
        // Y down, as most tools draw normal maps, turned from the decal's space, whose up is y.
        const Color texel = sample(*decal.normal, x, z, false);
        const float nx = (texel[0] * 2.0F) - 1.0F;
        const float ny = (texel[1] * -2.0F) + 1.0F;
        const float nz = std::sqrt(std::max(0.0F, 1.0F - ((nx * nx) + (ny * ny))));
        Vec3 turned = decal.place.basis({nx, nz, ny});
        const real_t length =
            std::sqrt((turned.x * turned.x) + (turned.y * turned.y) + (turned.z * turned.z));
        if (length > 0) {
            turned = turned * (real_t{1} / length);
        }
        ground.normal = ground.normal + ((turned - ground.normal) * alpha);
    }
}

} // namespace

Vec2 VirtualTextureLayout::extent(int level) const {
    const float across = std::ldexp(1.0F, -std::clamp(level, 0, 30));
    return {size.x * across, size.y * across};
}

Vec2 VirtualTextureLayout::corner(const VirtualTile& tile) const {
    const Vec2 e = extent(tile.level);
    return {min.x + (e.x * static_cast<real_t>(tile.x)),
            min.y + (e.y * static_cast<real_t>(tile.z))};
}

Result<VirtualTextureLayout> virtual_texture_layout(const world::VirtualTexture3D& vt,
                                                    Vec3 origin) {
    const auto power_of_two = [](int n) { return n > 0 && (n & (n - 1)) == 0; };
    if (!power_of_two(vt.resolution) || vt.resolution < 256 || vt.resolution > 65536) {
        return make_error(ErrorCode::InvalidArgument,
                          "resolution is a power of two from 256 to 65536, not " +
                              std::to_string(vt.resolution));
    }
    if (vt.tile_size != 64 && vt.tile_size != 128 && vt.tile_size != 256) {
        return make_error(ErrorCode::InvalidArgument,
                          "tile_size is 64, 128 or 256, not " + std::to_string(vt.tile_size));
    }
    if (!(vt.size.x > 0.0F) || !(vt.size.y > 0.0F)) {
        return make_error(ErrorCode::InvalidArgument, "size is above 0 both ways");
    }
    VirtualTextureLayout layout;
    layout.size = vt.size;
    layout.min = {origin.x - (vt.size.x * 0.5F), origin.z - (vt.size.y * 0.5F)};
    layout.tile_size = vt.tile_size;
    int levels = 1;
    for (int across = vt.tile_size; across < vt.resolution; across <<= 1) {
        ++levels;
    }
    layout.levels = levels;
    return layout;
}

std::optional<VirtualTile> virtual_tile_for(const VirtualTextureLayout& layout, Vec2 lo, Vec2 hi,
                                            int level) {
    const real_t slack = 1.0e-4F * std::max(layout.size.x, layout.size.y);
    if (lo.x < layout.min.x - slack || lo.y < layout.min.y - slack ||
        hi.x > layout.min.x + layout.size.x + slack ||
        hi.y > layout.min.y + layout.size.y + slack) {
        return std::nullopt;
    }
    for (int l = std::clamp(level, 0, layout.levels - 1); l >= 0; --l) {
        const Vec2 e = layout.extent(l);
        const int count = 1 << l;
        const auto cell = [&](real_t at, real_t min, real_t across, bool upper) {
            real_t t = (at - min) / across;
            // A box ending on a tile's edge belongs to the tile before it.
            t = upper ? std::ceil(t - (slack / across)) - 1 : std::floor(t + (slack / across));
            return std::clamp(static_cast<int>(t), 0, count - 1);
        };
        const int x0 = cell(lo.x, layout.min.x, e.x, false);
        const int x1 = cell(hi.x, layout.min.x, e.x, true);
        const int z0 = cell(lo.y, layout.min.y, e.y, false);
        const int z1 = cell(hi.y, layout.min.y, e.y, true);
        if (x0 == x1 && z0 == z1) {
            return VirtualTile{.level = l, .x = x0, .z = z0};
        }
    }
    return VirtualTile{};
}

int virtual_level_for(const VirtualTextureLayout& layout, float extent) {
    const float smaller =
        std::min(static_cast<float>(layout.size.x), static_cast<float>(layout.size.y));
    if (!(extent > 0.0F) || extent >= smaller) {
        return 0;
    }
    const int level = static_cast<int>(std::floor(std::log2(smaller / extent)));
    return std::clamp(level, 0, layout.levels - 1);
}

VirtualTileImages bake_virtual_tile(const VirtualTextureLayout& layout, const VirtualTile& tile,
                                    const VirtualGround& ground) {
    const auto size = static_cast<std::uint32_t>(layout.tile_size);
    VirtualTileImages out;
    out.albedo.width = size;
    out.albedo.height = size;
    out.albedo.pixels.resize(static_cast<std::size_t>(size) * size * 4);
    out.normal = out.albedo;
    const Vec2 corner = layout.corner(tile);
    const Vec2 extent = layout.extent(tile.level);
    const bool has_terrain = ground.data != nullptr && ground.terrain != nullptr &&
                             !ground.data->empty() && ground.cells.x.x != 0 &&
                             ground.cells.z.z != 0;
    const auto r = has_terrain ? static_cast<float>(ground.data->resolution) : 0.0F;
    for (std::uint32_t row = 0; row < size; ++row) {
        for (std::uint32_t column = 0; column < size; ++column) {
            const real_t x =
                corner.x +
                (extent.x * ((static_cast<real_t>(column) + 0.5F) / static_cast<real_t>(size)));
            const real_t z =
                corner.y +
                (extent.y * ((static_cast<real_t>(row) + 0.5F) / static_cast<real_t>(size)));
            Ground here;
            Vec3 point{x, 0.0F, z};
            if (has_terrain) {
                const float cx =
                    std::clamp(static_cast<float>((x - ground.cells.origin.x) / ground.cells.x.x),
                               0.0F, r - 1.0F);
                const float cz =
                    std::clamp(static_cast<float>((z - ground.cells.origin.z) / ground.cells.z.z),
                               0.0F, r - 1.0F);
                here = terrain_ground(ground, cx, cz);
                point = ground.cells.apply({cx, height_at(*ground.data, cx, cz), cz});
                point.x = x;
                point.z = z;
            }
            for (const VirtualDecal& decal : ground.decals) {
                apply_decal(decal, point, here);
            }
            const std::size_t at = ((static_cast<std::size_t>(row) * size) + column) * 4;
            out.albedo.pixels[at] = byte(linear_to_srgb(here.color[0]));
            out.albedo.pixels[at + 1] = byte(linear_to_srgb(here.color[1]));
            out.albedo.pixels[at + 2] = byte(linear_to_srgb(here.color[2]));
            out.albedo.pixels[at + 3] = byte(here.roughness);
            const Vec3 n = here.normal;
            out.normal.pixels[at] = byte((static_cast<float>(n.x) * 0.5F) + 0.5F);
            out.normal.pixels[at + 1] = byte((static_cast<float>(-n.z) * 0.5F) + 0.5F);
            out.normal.pixels[at + 2] = byte((static_cast<float>(n.y) * 0.5F) + 0.5F);
            out.normal.pixels[at + 3] = 255;
        }
    }
    return out;
}

} // namespace slash::scene3d
