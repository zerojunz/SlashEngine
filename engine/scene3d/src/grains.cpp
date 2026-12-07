// Grains drawn as discs facing the camera (slash/scene3d/grains.hpp).
#include "slash/scene3d/grains.hpp"

#include "slash/render/particles3d.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/particle_collision.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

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

void grain_surface(const world::GrainsRecipe& recipe, const world::Grains& grains, Vec3f shift,
                   std::vector<render::Vertex3D>& vertices, std::vector<std::uint32_t>& indices) {
    vertices.clear();
    indices.clear();
    if (grains.size() == 0) {
        return;
    }
    // Each grain's bump: (1 - d^2 / reach^2)^3 out to reach; the surface where the sum is what a
    // lone grain's is 1.3 radii out.
    const float reach = recipe.radius * 2.5F;
    const float reach2 = reach * reach;
    const auto bump = [&](float d2) {
        const float t = std::max(0.0F, 1.0F - (d2 / reach2));
        return t * t * t;
    };
    const float level = bump(recipe.radius * recipe.radius * 1.69F);
    Vec3f low = grains.position.front();
    Vec3f high = low;
    for (const Vec3f& p : grains.position) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    float cell = recipe.radius * 1.25F;
    const Vec3f margin{reach + cell, reach + cell, reach + cell};
    low = low - margin;
    high = high + margin;
    // At most 96 cells along each side; past it, cells grow.
    const float widest = std::max({high.x - low.x, high.y - low.y, high.z - low.z});
    cell = std::max(cell, widest / 96.0F);
    const auto cells = [&](float extent) {
        return std::max(1, static_cast<int>(std::ceil(extent / cell)));
    };
    const int nx = cells(high.x - low.x);
    const int ny = cells(high.y - low.y);
    const int nz = cells(high.z - low.z);
    const auto size_of = [](int v) { return static_cast<std::size_t>(v); };
    const auto corner_at = [&](int x, int y, int z) {
        return (((size_of(z) * size_of(ny + 1)) + size_of(y)) * size_of(nx + 1)) + size_of(x);
    };
    const std::size_t corners = size_of(nx + 1) * size_of(ny + 1) * size_of(nz + 1);
    std::vector<float> field(corners, 0.0F);
    std::vector<float> nearest(corners, 3.0e38F);
    std::vector<std::uint32_t> owner(corners, 0);
    const int span = static_cast<int>(std::ceil(reach / cell));
    for (std::size_t i = 0; i < grains.size(); ++i) {
        const Vec3f p = grains.position[i];
        const int cx = static_cast<int>(std::floor((p.x - low.x) / cell));
        const int cy = static_cast<int>(std::floor((p.y - low.y) / cell));
        const int cz = static_cast<int>(std::floor((p.z - low.z) / cell));
        for (int z = std::max(cz - span, 0); z <= std::min(cz + span + 1, nz); ++z) {
            for (int y = std::max(cy - span, 0); y <= std::min(cy + span + 1, ny); ++y) {
                for (int x = std::max(cx - span, 0); x <= std::min(cx + span + 1, nx); ++x) {
                    const Vec3f at{low.x + (static_cast<float>(x) * cell),
                                   low.y + (static_cast<float>(y) * cell),
                                   low.z + (static_cast<float>(z) * cell)};
                    const Vec3f d = at - p;
                    const float d2 = (d.x * d.x) + (d.y * d.y) + (d.z * d.z);
                    if (d2 >= reach2) {
                        continue;
                    }
                    const std::size_t c = corner_at(x, y, z);
                    field[c] += bump(d2);
                    if (d2 < nearest[c]) {
                        nearest[c] = d2;
                        owner[c] = static_cast<std::uint32_t>(i);
                    }
                }
            }
        }
    }
    std::vector<std::array<std::uint8_t, 4>> colors(grains.size());
    for (std::size_t i = 0; i < grains.size(); ++i) {
        colors[i] = bytes_of(world::grain_color(recipe, grains, i));
    }
    const bool textured = grains.uv.size() == grains.size();
    // A corner in each cell the surface passes through, where the edges it crosses average.
    constexpr std::array<std::array<int, 3>, 8> kCube{
        {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}}};
    constexpr std::array<std::array<std::size_t, 2>, 12> kEdges{{{0, 1},
                                                                 {2, 3},
                                                                 {4, 5},
                                                                 {6, 7},
                                                                 {0, 2},
                                                                 {1, 3},
                                                                 {4, 6},
                                                                 {5, 7},
                                                                 {0, 4},
                                                                 {1, 5},
                                                                 {2, 6},
                                                                 {3, 7}}};
    const auto cell_at = [&](int x, int y, int z) {
        return (((size_of(z) * size_of(ny)) + size_of(y)) * size_of(nx)) + size_of(x);
    };
    std::vector<std::uint32_t> made(size_of(nx) * size_of(ny) * size_of(nz), UINT32_MAX);
    for (int z = 0; z < nz; ++z) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                std::array<float, 8> v{};
                std::array<std::size_t, 8> at{};
                int in = 0;
                for (std::size_t k = 0; k < 8; ++k) {
                    at[k] = corner_at(x + kCube[k][0], y + kCube[k][1], z + kCube[k][2]);
                    v[k] = field[at[k]];
                    in += v[k] > level ? 1 : 0;
                }
                if (in == 0 || in == 8) {
                    continue;
                }
                Vec3f sum;
                int crossed = 0;
                for (const auto& [a, b] : kEdges) {
                    if ((v[a] > level) == (v[b] > level)) {
                        continue;
                    }
                    const float t = (level - v[a]) / (v[b] - v[a]);
                    const auto axis = [&](std::size_t k) {
                        return static_cast<float>(kCube[a][k]) +
                               ((static_cast<float>(kCube[b][k] - kCube[a][k])) * t);
                    };
                    sum = sum + Vec3f{axis(0), axis(1), axis(2)};
                    ++crossed;
                }
                const Vec3f local = sum * (1.0F / static_cast<float>(crossed));
                // The trilinear field's slope there: the surface's normal points down it.
                Vec3f slope;
                for (std::size_t k = 0; k < 8; ++k) {
                    const float wx = kCube[k][0] == 1 ? local.x : 1.0F - local.x;
                    const float wy = kCube[k][1] == 1 ? local.y : 1.0F - local.y;
                    const float wz = kCube[k][2] == 1 ? local.z : 1.0F - local.z;
                    const float sx = kCube[k][0] == 1 ? 1.0F : -1.0F;
                    const float sy = kCube[k][1] == 1 ? 1.0F : -1.0F;
                    const float sz = kCube[k][2] == 1 ? 1.0F : -1.0F;
                    slope = slope +
                            Vec3f{v[k] * sx * wy * wz, v[k] * sy * wx * wz, v[k] * sz * wx * wy};
                }
                const Vec3f normal = unit3(slope * -1.0F, {0.0F, 1.0F, 0.0F});
                const Vec3f place{low.x + ((static_cast<float>(x) + local.x) * cell),
                                  low.y + ((static_cast<float>(y) + local.y) * cell),
                                  low.z + ((static_cast<float>(z) + local.z) * cell)};
                // The grain nearest it, of those nearest its cell's corners.
                std::uint32_t grain = owner[at[0]];
                float best = 3.0e38F;
                for (std::size_t k = 0; k < 8; ++k) {
                    if (nearest[at[k]] > 1.0e38F) {
                        continue;
                    }
                    const Vec3f d = grains.position[owner[at[k]]] - place;
                    const float d2 = (d.x * d.x) + (d.y * d.y) + (d.z * d.z);
                    if (d2 < best) {
                        best = d2;
                        grain = owner[at[k]];
                    }
                }
                render::Vertex3D vertex;
                const Vec3f moved = place + shift;
                vertex.position = {moved.x, moved.y, moved.z};
                vertex.normal = {normal.x, normal.y, normal.z};
                const Vec3f side = unit3(cross3({0.0F, 1.0F, 0.0F}, normal), {1.0F, 0.0F, 0.0F});
                vertex.tangent = {side.x, side.y, side.z, 1.0F};
                vertex.uv = textured ? std::array<float, 2>{grains.uv[grain].x, grains.uv[grain].y}
                                     : std::array<float, 2>{0.5F, 0.5F};
                vertex.rgba = colors[grain];
                made[cell_at(x, y, z)] = static_cast<std::uint32_t>(vertices.size());
                vertices.push_back(vertex);
            }
        }
    }
    // A quad across each edge the surface crosses, joining the four cells round it, wound
    // clockwise seen from outside.
    const auto quad = [&](std::array<std::size_t, 4> around, Vec3f out) {
        std::array<std::uint32_t, 4> q{};
        for (std::size_t k = 0; k < 4; ++k) {
            q[k] = made[around[k]];
            if (q[k] == UINT32_MAX) {
                return;
            }
        }
        const auto p = [&](std::uint32_t k) {
            const auto& f = vertices[k].position;
            return Vec3f{f[0], f[1], f[2]};
        };
        const Vec3f n = cross3(p(q[1]) - p(q[0]), p(q[2]) - p(q[0]));
        if ((n.x * out.x) + (n.y * out.y) + (n.z * out.z) < 0.0F) {
            std::swap(q[1], q[3]);
        }
        indices.insert(indices.end(), {q[0], q[2], q[1], q[0], q[3], q[2]});
    };
    for (int z = 1; z < nz; ++z) {
        for (int y = 1; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const float a = field[corner_at(x, y, z)];
                const float b = field[corner_at(x + 1, y, z)];
                if ((a > level) != (b > level)) {
                    quad({cell_at(x, y - 1, z - 1), cell_at(x, y, z - 1), cell_at(x, y, z),
                          cell_at(x, y - 1, z)},
                         {a > level ? 1.0F : -1.0F, 0.0F, 0.0F});
                }
            }
        }
    }
    for (int z = 1; z < nz; ++z) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 1; x < nx; ++x) {
                const float a = field[corner_at(x, y, z)];
                const float b = field[corner_at(x, y + 1, z)];
                if ((a > level) != (b > level)) {
                    quad({cell_at(x - 1, y, z - 1), cell_at(x, y, z - 1), cell_at(x, y, z),
                          cell_at(x - 1, y, z)},
                         {0.0F, a > level ? 1.0F : -1.0F, 0.0F});
                }
            }
        }
    }
    for (int z = 0; z < nz; ++z) {
        for (int y = 1; y < ny; ++y) {
            for (int x = 1; x < nx; ++x) {
                const float a = field[corner_at(x, y, z)];
                const float b = field[corner_at(x, y, z + 1)];
                if ((a > level) != (b > level)) {
                    quad({cell_at(x - 1, y - 1, z), cell_at(x, y - 1, z), cell_at(x, y, z),
                          cell_at(x - 1, y, z)},
                         {0.0F, 0.0F, a > level ? 1.0F : -1.0F});
                }
            }
        }
    }
}

world::GrainsVolume grains_volume(const Model& model) {
    world::GrainsVolume out;
    for (const ModelPart& part : model.parts) {
        if (part.mesh >= model.meshes.size()) {
            continue;
        }
        for (const ModelSurface& surface : model.meshes[part.mesh].surfaces) {
            const auto first = static_cast<std::uint32_t>(out.positions.size());
            for (const render::Vertex3D& v : surface.vertices) {
                out.positions.push_back(to_float(
                    part.transform.apply(Vec3{v.position[0], v.position[1], v.position[2]})));
                out.uvs.push_back({v.uv[0], v.uv[1]});
            }
            for (const std::uint32_t index : surface.indices) {
                out.indices.push_back(first + index);
            }
        }
    }
    return out;
}

void install_grains_colliders(world::World& world, SdfLoader sdfs) {
    // Each SDF texture cut into its slices once, again when its file changes.
    struct CutSdf {
        std::shared_ptr<const render::Gray16> texture;
        std::shared_ptr<const render::ParticleSdf3D> sdf;
    };
    using Key = std::tuple<std::string, int, int>;
    auto cut = std::make_shared<std::map<Key, CutSdf>>();
    world::set_grains_contact_source(
        world, [sdfs = std::move(sdfs), cut](const world::World& w) -> world::GrainsContacts {
            const auto& ecs = w.ecs();
            if (ecs.view<const world::ParticleColliderSphere3D>().empty() &&
                ecs.view<const world::ParticleColliderBox3D>().empty() &&
                ecs.view<const world::ParticleColliderSdf3D>().empty()) {
                return {};
            }
            const world::Tree3D tree(w);
            std::vector<render::ParticleCollider3D> colliders;
            const auto scale_of = [](const world::Affine3D& t) {
                const auto len = [](Vec3 v) {
                    return std::sqrt(static_cast<float>((v.x * v.x) + (v.y * v.y) + (v.z * v.z)));
                };
                return Vec3f{len(t.x), len(t.y), len(t.z)};
            };
            const auto add = [&](entt::entity entity, render::ColliderShape3D shape, Vec3f extents,
                                 std::shared_ptr<const render::ParticleSdf3D> sdf) {
                if (!tree.visible(entity) || colliders.size() >= render::kMaxParticleColliders3D) {
                    return;
                }
                const world::Affine3D global = tree.global(entity);
                const Vec3f scale = scale_of(global);
                render::ParticleCollider3D out;
                out.shape = shape;
                out.transform = particle_transform(world::orthonormalized(global));
                if (shape == render::ColliderShape3D::Sphere) {
                    const float radius = extents.x * ((scale.x + scale.y + scale.z) / 3.0F);
                    out.extents = {radius, radius, radius};
                } else {
                    out.extents = {extents.x * scale.x, extents.y * scale.y, extents.z * scale.z};
                    out.scale = (scale.x + scale.y + scale.z) / 3.0F;
                    out.sdf = std::move(sdf);
                }
                colliders.push_back(std::move(out));
            };
            for (const auto [entity, c] :
                 ecs.view<const world::ParticleColliderSphere3D>().each()) {
                add(entity, render::ColliderShape3D::Sphere, {c.radius, c.radius, c.radius},
                    nullptr);
            }
            for (const auto [entity, c] : ecs.view<const world::ParticleColliderBox3D>().each()) {
                add(entity, render::ColliderShape3D::Box, to_float(c.size * 0.5F), nullptr);
            }
            for (const auto [entity, c] : ecs.view<const world::ParticleColliderSdf3D>().each()) {
                if (c.texture.empty() || !sdfs) {
                    continue; // not baked yet: nothing to collide with
                }
                auto texture = sdfs(c.texture);
                if (!texture) {
                    continue;
                }
                CutSdf& kept = (*cut)[Key{c.texture, c.slices_horizontal, c.slices_vertical}];
                if (kept.texture != texture.value()) {
                    auto made =
                        particle_sdf(*texture.value(), c.slices_horizontal, c.slices_vertical);
                    if (!made) {
                        continue;
                    }
                    kept.texture = texture.value();
                    kept.sdf =
                        std::make_shared<const render::ParticleSdf3D>(std::move(made).value());
                }
                add(entity, render::ColliderShape3D::Sdf, to_float(c.size * 0.5F), kept.sdf);
            }
            if (colliders.empty()) {
                return {};
            }
            return [colliders = std::move(colliders)](Vec3f p, float radius) {
                const render::ParticleContact3D touched =
                    render::particle_contact_3d(colliders, p, radius);
                return world::GrainContact{
                    .touched = touched.collided, .normal = touched.normal, .depth = touched.depth};
            };
        });
}

void install_grains_models(world::World& world, ModelLoader load) {
    world::set_grains_model_reader(
        world,
        [load = std::move(load)](
            const std::string& path) -> Result<std::shared_ptr<const world::GrainsVolume>> {
            auto model = load(path);
            if (!model) {
                return model.error();
            }
            return std::make_shared<const world::GrainsVolume>(grains_volume(*model.value()));
        });
}

render::GrainsSolveDesc grains_solve_desc(const world::GrainsPasses& passes) {
    const world::GrainsRecipe& recipe = *passes.recipe;
    const std::size_t n = passes.predicted.size();
    render::GrainsSolveDesc desc;
    desc.places.reserve(n);
    desc.fixed.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3f p = passes.predicted[i];
        float phase = render::kGrainFree;
        if (passes.phase[i] == world::GrainPhase::Attached) {
            phase = render::kGrainAttached;
        } else if (passes.phase[i] == world::GrainPhase::Dormant) {
            phase = render::kGrainDormant;
        }
        desc.places.push_back({p.x, p.y, p.z, phase});
        const Vec3f was = passes.position[i];
        const Vec3f to = passes.target[i];
        desc.fixed.push_back({was.x, was.y, was.z, 0.0F});
        desc.fixed.push_back({to.x, to.y, to.z, 0.0F});
    }
    desc.neighbor_counts.assign(passes.neighbor_counts.begin(), passes.neighbor_counts.end());
    desc.neighbors.assign(passes.neighbors.begin(), passes.neighbors.end());
    desc.link_start.assign(passes.link_start.begin(), passes.link_start.end());
    desc.link_other.assign(passes.link_other.begin(), passes.link_other.end());
    desc.link_rest.assign(passes.link_rest.begin(), passes.link_rest.end());
    desc.iterations = recipe.iterations;
    desc.flat = recipe.flat;
    desc.spacing = 2.0F * recipe.radius;
    desc.radius = recipe.radius;
    desc.friction = recipe.friction;
    desc.clumping = recipe.clumping;
    desc.glue_stiffness = recipe.glue_stiffness;
    desc.attach_stiffness = recipe.attach_stiffness;
    if (passes.bounds != nullptr) {
        desc.bounded = true;
        const auto rows = [](const world::Affine3D& a) {
            std::array<std::array<float, 4>, 3> out{};
            const std::array<Vec3, 4> columns{a.x, a.y, a.z, a.origin};
            for (std::size_t c = 0; c < 4; ++c) {
                out[0].at(c) = static_cast<float>(columns.at(c).x);
                out[1].at(c) = static_cast<float>(columns.at(c).y);
                out[2].at(c) = static_cast<float>(columns.at(c).z);
            }
            return out;
        };
        desc.place = rows(*passes.bounds);
        desc.unplace = rows(passes.bounds->inverse());
        desc.half = {passes.bounds_half.x, passes.bounds_half.y, passes.bounds_half.z};
    }
    return desc;
}

void install_grains_solver(world::World& world, render::RenderDevice& device) {
    if (!device.gpu_grains()) {
        world::set_grains_solver(world, {});
        return;
    }
    world::set_grains_solver(world,
                             [&device](const world::GrainsPasses& passes, std::vector<Vec3f>& out) {
                                 auto solved = device.solve_grains(grains_solve_desc(passes));
                                 if (!solved) {
                                     return false;
                                 }
                                 out.clear();
                                 out.reserve(solved.value().size());
                                 for (const std::array<float, 4>& p : solved.value()) {
                                     out.push_back({p[0], p[1], p[2]});
                                 }
                                 return true;
                             });
}

} // namespace slash::scene3d
