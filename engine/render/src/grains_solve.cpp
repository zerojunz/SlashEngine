#include "grains_gpu.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/grains.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>

namespace slash::render {

namespace {

using Float3 = std::array<float, 3>;

Float3 xyz(const std::array<float, 4>& v) {
    return {v[0], v[1], v[2]};
}
Float3 add(Float3 a, Float3 b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
Float3 sub(Float3 a, Float3 b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Float3 scale(Float3 a, float s) {
    return {a[0] * s, a[1] * s, a[2] * s};
}
float dot(Float3 a, Float3 b) {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}
float length(Float3 a) {
    return std::sqrt(dot(a, a));
}

float inverse_mass(float phase) {
    return phase > 1.5F ? 0.0F : 1.0F;
}

Float3 placed(const std::array<std::array<float, 4>, 3>& rows, Float3 p) {
    Float3 out{};
    for (std::size_t r = 0; r < 3; ++r) {
        out.at(r) = dot(xyz(rows.at(r)), p) + rows.at(r)[3];
    }
    return out;
}

Float3 keep_in(const GrainsSolveDesc& desc, Float3 p) {
    Float3 local = placed(desc.unplace, p);
    bool out_of = false;
    for (std::size_t axis = 0; axis < (desc.flat ? 2U : 3U); ++axis) {
        const float limit = std::max(desc.half.at(axis) - desc.radius, 0.0F);
        if (local.at(axis) > limit) {
            local.at(axis) = limit;
            out_of = true;
        } else if (local.at(axis) < -limit) {
            local.at(axis) = -limit;
            out_of = true;
        }
    }
    if (!out_of) {
        return p;
    }
    Float3 out = placed(desc.place, local);
    if (desc.flat) {
        out[2] = 0.0F;
    }
    return out;
}

// One pass for grain i, from the last pass's places.
std::array<float, 4> pass(const GrainsSolveDesc& desc,
                          const std::vector<std::array<float, 4>>& places, std::size_t i) {
    const Float3 p = xyz(places[i]);
    const float phase = places[i][3];
    const float wi = inverse_mass(phase);
    Float3 delta{};
    if (wi > 0.0F) {
        const Float3 moved_i = sub(p, xyz(desc.fixed[i * 2]));
        Float3 d{};
        int constraints = 0;
        Float3 grip_fix{};
        int gripping = 0;
        const std::size_t found = desc.neighbor_counts[i];
        for (std::size_t k = 0; k < found; ++k) {
            const std::uint32_t j = desc.neighbors[(i * kGrainNeighbors) + k];
            const Float3 r = sub(p, xyz(places[j]));
            const float distance = length(r);
            if (distance <= 1e-9F) {
                continue;
            }
            const Float3 normal = scale(r, 1.0F / distance);
            const float wj = inverse_mass(places[j][3]);
            const float share = wi / (wi + wj);
            if (distance < desc.spacing) {
                const float depth = desc.spacing - distance;
                const Float3 fix = scale(normal, depth * share);
                const Float3 slide_all =
                    sub(moved_i, sub(xyz(places[j]), xyz(desc.fixed[std::size_t{j} * 2])));
                const Float3 slide = sub(slide_all, scale(normal, dot(slide_all, normal)));
                const float slid = length(slide);
                if (slid > 1e-9F && desc.friction > 0.0F) {
                    const float grip = desc.friction * depth;
                    const float taken = slid <= grip ? 1.0F : grip / slid;
                    grip_fix = sub(grip_fix, scale(slide, taken * share));
                    ++gripping;
                }
                d = add(d, fix);
                ++constraints;
            } else if (desc.clumping > 0.0F && phase < 0.5F && places[j][3] < 0.5F) {
                d = sub(d, scale(normal, (distance - desc.spacing) * desc.clumping * share));
                ++constraints;
            }
        }
        for (std::uint32_t k = desc.link_start[i]; k < desc.link_start[i + 1]; ++k) {
            const float rest = desc.link_rest[k];
            if (rest < 0.0F) {
                continue;
            }
            const std::uint32_t j = desc.link_other[k];
            const Float3 r = sub(p, xyz(places[j]));
            const float distance = length(r);
            if (distance <= 1e-9F) {
                continue;
            }
            const float wj = inverse_mass(places[j][3]);
            const float share = wi / (wi + wj);
            d = sub(d, scale(r, (distance - rest) / distance * share * desc.glue_stiffness));
            ++constraints;
        }
        if (phase > 0.5F) {
            d = add(d, scale(sub(xyz(desc.fixed[(i * 2) + 1]), p), desc.attach_stiffness));
            ++constraints;
        }
        if (constraints > 0) {
            delta = scale(d, std::min(1.0F, 1.5F / static_cast<float>(constraints)));
        }
        if (gripping > 0) {
            delta = add(delta, scale(grip_fix, 1.0F / static_cast<float>(gripping)));
        }
    }
    Float3 out = add(p, delta);
    if (desc.flat) {
        out[2] = 0.0F;
    }
    if (wi > 0.0F && desc.bounded) {
        out = keep_in(desc, out);
    }
    return {out[0], out[1], out[2], phase};
}

} // namespace

std::vector<std::array<float, 4>> solve_grains(const GrainsSolveDesc& desc) {
    std::vector<std::array<float, 4>> places = desc.places;
    std::vector<std::array<float, 4>> next(places.size());
    for (int iteration = 0; iteration < desc.iterations; ++iteration) {
        for (std::size_t i = 0; i < places.size(); ++i) {
            next[i] = pass(desc, places, i);
        }
        places.swap(next);
    }
    return places;
}

namespace detail {

Result<GrainsWords> grains_words(const GrainsSolveDesc& desc) {
    const std::size_t n = desc.places.size();
    if (n == 0 || n > kMaxGpuGrains) {
        return Error{ErrorCode::InvalidArgument,
                     "a solve takes between 1 and " + std::to_string(kMaxGpuGrains) + " grains"};
    }
    if (desc.fixed.size() != n * 2 || desc.neighbor_counts.size() != n ||
        desc.neighbors.size() != n * kGrainNeighbors || desc.link_start.size() != n + 1 ||
        desc.link_other.size() != desc.link_rest.size() ||
        desc.link_start.back() != desc.link_other.size()) {
        return Error{ErrorCode::InvalidArgument, "a solve's arrays don't fit its grains"};
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (desc.neighbor_counts[i] > kGrainNeighbors ||
            desc.link_start[i] > desc.link_start[i + 1]) {
            return Error{ErrorCode::InvalidArgument,
                         "a solve's grain " + std::to_string(i) +
                             " has its neighbors or links out of order"};
        }
        for (std::size_t k = 0; k < desc.neighbor_counts[i]; ++k) {
            if (desc.neighbors[(i * kGrainNeighbors) + k] >= n) {
                return Error{ErrorCode::InvalidArgument, "a solve names a grain past the last"};
            }
        }
    }
    if (std::ranges::any_of(desc.link_other, [&](std::uint32_t j) { return j >= n; })) {
        return Error{ErrorCode::InvalidArgument, "a solve's link names a grain past the last"};
    }
    GrainsWords out;
    out.fixed = desc.fixed;
    out.neighbors.reserve(n + desc.neighbors.size());
    for (const std::uint8_t count : desc.neighbor_counts) {
        out.neighbors.push_back(count);
    }
    out.neighbors.insert(out.neighbors.end(), desc.neighbors.begin(), desc.neighbors.end());
    out.links.reserve(n + 1 + (desc.link_other.size() * 2));
    out.links.insert(out.links.end(), desc.link_start.begin(), desc.link_start.end());
    for (std::size_t k = 0; k < desc.link_other.size(); ++k) {
        out.links.push_back(desc.link_other[k]);
        out.links.push_back(slash::bit_cast<std::uint32_t>(desc.link_rest[k]));
    }
    // A shader reads a word even when there are no links.
    out.links.push_back(0);
    GrainsUniforms& u = out.uniforms;
    u.counts = {static_cast<std::uint32_t>(n), desc.flat ? 1U : 0U, desc.bounded ? 1U : 0U,
                kGrainNeighbors};
    u.solve = {desc.spacing, desc.friction, desc.clumping, desc.glue_stiffness};
    u.more = {desc.attach_stiffness, desc.radius, 0.0F, 0.0F};
    u.place = desc.place;
    u.unplace = desc.unplace;
    u.half = {desc.half[0], desc.half[1], desc.half[2], 0.0F};
    return out;
}

std::array<std::uint32_t, 2> grain_groups(std::uint32_t count) {
    constexpr std::uint32_t kAcross = 65536 / kGrainThreads;
    const std::uint32_t groups = (count + kGrainThreads - 1) / kGrainThreads;
    return {std::min(groups, kAcross), (groups + kAcross - 1) / kAcross};
}

} // namespace detail

} // namespace slash::render
