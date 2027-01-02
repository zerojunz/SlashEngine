#include "slash/procedural/pcg_streaming.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace slash::procedural {

namespace {

[[nodiscard]] std::optional<std::int32_t> floor_to_i32(double v) noexcept {
    if (!std::isfinite(v)) {
        return std::nullopt;
    }
    const double f = std::floor(v);
    if (f < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
        f > static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(f);
}

void apply_subgraph(const PcgSubgraph& sub, std::vector<PcgRichPoint>& points) {
    for (const PcgSubgraphStep& step : sub.steps) {
        if (step.op == "set_attribute" && !step.attribute_name.empty()) {
            for (PcgRichPoint& p : points) {
                p.attributes[step.attribute_name] = step.attribute_value;
            }
        } else if (step.op == "scale") {
            const float factor = (std::isfinite(step.scale_factor) && step.scale_factor > 0.0F)
                                     ? step.scale_factor
                                     : 1.0F;
            for (PcgRichPoint& p : points) {
                p.base.scale *= factor;
            }
        } else if (step.op == "filter_density") {
            const float lo = std::isfinite(step.min_value) ? step.min_value : 0.0F;
            const float hi = std::isfinite(step.max_value) ? step.max_value : 1.0F;
            std::erase_if(points, [lo, hi](const PcgRichPoint& p) {
                return p.base.density < lo || p.base.density > hi;
            });
        }
    }
}

}

PcgPartitionGrid::PcgPartitionGrid(float base_cell_size) noexcept
    : base_cell_size_((std::isfinite(base_cell_size) && base_cell_size > 1.0F)
                          ? std::min(base_cell_size, 1.0e6F)
                          : 64.0F) {}

float PcgPartitionGrid::cell_size_for_level(std::uint8_t level) const noexcept {
    const std::uint8_t clamped = std::min<std::uint8_t>(level, 6U);
    return base_cell_size_ * static_cast<float>(1U << clamped);
}

void PcgPartitionGrid::register_subgraph(PcgSubgraph subgraph) {
    if (subgraph.name.empty()) {
        return;
    }
    std::string key = subgraph.name;
    subgraphs_.insert_or_assign(std::move(key), std::move(subgraph));
}

const PcgSubgraph* PcgPartitionGrid::find_subgraph(std::string_view name) const noexcept {
    const auto it = subgraphs_.find(name);
    return it != subgraphs_.end() ? &it->second : nullptr;
}

std::vector<PcgRichPoint>
PcgPartitionGrid::evaluate_cell(PcgPartitionCoord coord, float spacing, std::uint32_t world_seed,
                                const std::vector<std::string>& subgraph_pipeline) const {
    coord.level = std::min<std::uint8_t>(coord.level, 6U);
    const float cell_size = cell_size_for_level(coord.level);
    if (!std::isfinite(cell_size) || cell_size <= 0.0F) {
        return {};
    }
    const float safe_spacing =
        (std::isfinite(spacing) && spacing > 0.25F) ? spacing : std::max(cell_size * 0.25F, 1.0F);
    const double x0_d = static_cast<double>(coord.gx) * static_cast<double>(cell_size);
    const double z0_d = static_cast<double>(coord.gz) * static_cast<double>(cell_size);
    const double x1_d = x0_d + static_cast<double>(cell_size);
    const double z1_d = z0_d + static_cast<double>(cell_size);
    const auto x0 = static_cast<float>(x0_d);
    const auto z0 = static_cast<float>(z0_d);
    const auto x1 = static_cast<float>(x1_d);
    const auto z1 = static_cast<float>(z1_d);
    if (!std::isfinite(x0) || !std::isfinite(z0) || !std::isfinite(x1) || !std::isfinite(z1) ||
        !(x1 > x0) || !(z1 > z0)) {
        return {};
    }
    const std::array<float, 4> area{x0, z0, x1, z1};

    const std::uint32_t level_seed =
        pcg_hash(world_seed, static_cast<std::uint32_t>(coord.level), 0x517CC1B7U);
    const std::uint32_t cell_seed = pcg_hash(level_seed, static_cast<std::uint32_t>(coord.gx),
                                             static_cast<std::uint32_t>(coord.gz));
    const std::vector<PcgPoint> raw = pcg_grid(area, safe_spacing, 0.35F, cell_seed, false);

    std::vector<PcgRichPoint> out;
    out.reserve(raw.size());
    for (const PcgPoint& pt : raw) {
        PcgRichPoint rich;
        rich.base = pt;
        rich.base.density = pcg_unit(pt.seed, 19U);
        out.push_back(std::move(rich));
    }

    for (const std::string& sub_name : subgraph_pipeline) {
        if (const PcgSubgraph* sub = find_subgraph(sub_name); sub != nullptr) {
            apply_subgraph(*sub, out);
        }
    }
    return out;
}

std::size_t PcgPartitionGrid::stream_cells(Vec3 viewer, float load_radius, float unload_radius,
                                           std::uint8_t level, float spacing,
                                           std::uint32_t world_seed,
                                           const std::vector<std::string>& subgraph_pipeline) {
    if (!std::isfinite(viewer.x) || !std::isfinite(viewer.z)) {
        return cells_.size();
    }
    const std::uint8_t clamped_level = std::min<std::uint8_t>(level, 6U);
    const double cell_size = cell_size_for_level(clamped_level);
    if (!std::isfinite(cell_size) || cell_size <= 0.0) {
        return cells_.size();
    }
    const double load_r = (std::isfinite(load_radius) && load_radius > 0.0F)
                              ? static_cast<double>(load_radius)
                              : cell_size;
    const double unload_r = std::max((std::isfinite(unload_radius) && unload_radius > 0.0F)
                                         ? static_cast<double>(unload_radius)
                                         : load_r * 1.5,
                                     load_r);
    const double load_sq = load_r * load_r;
    const double unload_sq = unload_r * unload_r;
    const double vx = viewer.x;
    const double vz = viewer.z;

    for (auto it = cells_.begin(); it != cells_.end();) {
        if (it->first.level != clamped_level) {
            ++it;
            continue;
        }
        const double cx = (static_cast<double>(it->first.gx) + 0.5) * cell_size;
        const double cz = (static_cast<double>(it->first.gz) + 0.5) * cell_size;
        const double dx = cx - vx;
        const double dz = cz - vz;
        if (dx * dx + dz * dz > unload_sq) {
            it = cells_.erase(it);
        } else {
            ++it;
        }
    }

    const auto center_gx_opt = floor_to_i32(vx / cell_size);
    const auto center_gz_opt = floor_to_i32(vz / cell_size);
    if (!center_gx_opt.has_value() || !center_gz_opt.has_value()) {
        return cells_.size();
    }
    const std::int64_t center_gx = *center_gx_opt;
    const std::int64_t center_gz = *center_gz_opt;
    const double reach_d = std::ceil(load_r / cell_size);
    const int reach = (!std::isfinite(reach_d) || reach_d >= 32.0)
                          ? 32
                          : std::clamp(static_cast<int>(reach_d) + 1, 0, 32);

    constexpr std::int64_t kI32Min = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t kI32Max = std::numeric_limits<std::int32_t>::max();
    for (int dz = -reach; dz <= reach; ++dz) {
        for (int dx = -reach; dx <= reach; ++dx) {
            const std::int64_t gx64 = center_gx + dx;
            const std::int64_t gz64 = center_gz + dz;
            if (gx64 < kI32Min || gx64 > kI32Max || gz64 < kI32Min || gz64 > kI32Max) {
                continue;
            }
            const PcgPartitionCoord coord{static_cast<std::int32_t>(gx64),
                                          static_cast<std::int32_t>(gz64), clamped_level};
            if (cells_.contains(coord)) {
                continue;
            }
            const double cx = (static_cast<double>(coord.gx) + 0.5) * cell_size;
            const double cz = (static_cast<double>(coord.gz) + 0.5) * cell_size;
            const double ddx = cx - vx;
            const double ddz = cz - vz;
            if (ddx * ddx + ddz * ddz <= load_sq) {
                cells_.emplace(coord, evaluate_cell(coord, spacing, world_seed, subgraph_pipeline));
            }
        }
    }

    return cells_.size();
}

const std::vector<PcgRichPoint>*
PcgPartitionGrid::cell_points(PcgPartitionCoord coord) const noexcept {
    coord.level = std::min<std::uint8_t>(coord.level, 6U);
    const auto it = cells_.find(coord);
    return it != cells_.end() ? &it->second : nullptr;
}

PcgComputeBatch PcgPartitionGrid::pack_compute_batch(PcgPartitionCoord coord,
                                                     const std::vector<PcgRichPoint>& points) {
    coord.level = std::min<std::uint8_t>(coord.level, 6U);
    PcgComputeBatch batch;
    batch.coord = coord;
    batch.point_count = points.size();
    batch.pos_xyz.reserve(points.size() * 3U);
    batch.scale_density.reserve(points.size() * 2U);
    batch.seeds.reserve(points.size());
    for (const PcgRichPoint& p : points) {
        batch.pos_xyz.push_back(slash::to_float(p.base.position.x));
        batch.pos_xyz.push_back(slash::to_float(p.base.position.y));
        batch.pos_xyz.push_back(slash::to_float(p.base.position.z));
        batch.scale_density.push_back(p.base.scale);
        batch.scale_density.push_back(p.base.density);
        batch.seeds.push_back(p.base.seed);
    }
    return batch;
}

}
