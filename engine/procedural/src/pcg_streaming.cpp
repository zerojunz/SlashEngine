#include "slash/procedural/pcg_streaming.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace slash::procedural {

namespace {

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
    : base_cell_size_((std::isfinite(base_cell_size) && base_cell_size > 1.0F) ? base_cell_size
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
                                const std::vector<std::string>& subgraph_pipeline) {
    const float cell_size = cell_size_for_level(coord.level);
    const float safe_spacing =
        (std::isfinite(spacing) && spacing > 0.25F) ? spacing : std::max(cell_size * 0.25F, 1.0F);
    const float x0 = static_cast<float>(coord.gx) * cell_size;
    const float z0 = static_cast<float>(coord.gz) * cell_size;
    const std::array<float, 4> area{x0, z0, x0 + cell_size, z0 + cell_size};

    const std::uint32_t cell_seed =
        pcg_hash(world_seed ^ static_cast<std::uint32_t>(coord.level),
                 static_cast<std::uint32_t>(coord.gx), static_cast<std::uint32_t>(coord.gz));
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
    const float cell_size = cell_size_for_level(level);
    const float load_r =
        (std::isfinite(load_radius) && load_radius > 0.0F) ? load_radius : cell_size;
    const float unload_r = std::max(
        (std::isfinite(unload_radius) && unload_radius > 0.0F) ? unload_radius : load_r * 1.5F,
        load_r);
    const float load_sq = load_r * load_r;
    const float unload_sq = unload_r * unload_r;

    for (auto it = cells_.begin(); it != cells_.end();) {
        if (it->first.level != level) {
            ++it;
            continue;
        }
        const float cx = (static_cast<float>(it->first.gx) + 0.5F) * cell_size;
        const float cz = (static_cast<float>(it->first.gz) + 0.5F) * cell_size;
        const float dx = cx - static_cast<float>(viewer.x);
        const float dz = cz - static_cast<float>(viewer.z);
        if (dx * dx + dz * dz > unload_sq) {
            it = cells_.erase(it);
        } else {
            ++it;
        }
    }

    const auto center_gx =
        static_cast<std::int32_t>(std::floor(static_cast<float>(viewer.x) / cell_size));
    const auto center_gz =
        static_cast<std::int32_t>(std::floor(static_cast<float>(viewer.z) / cell_size));
    const int reach = std::clamp(static_cast<int>(std::ceil(load_r / cell_size)) + 1, 0, 32);

    for (int dz = -reach; dz <= reach; ++dz) {
        for (int dx = -reach; dx <= reach; ++dx) {
            const PcgPartitionCoord coord{center_gx + dx, center_gz + dz, level};
            if (cells_.contains(coord)) {
                continue;
            }
            const float cx = (static_cast<float>(coord.gx) + 0.5F) * cell_size;
            const float cz = (static_cast<float>(coord.gz) + 0.5F) * cell_size;
            const float ddx = cx - static_cast<float>(viewer.x);
            const float ddz = cz - static_cast<float>(viewer.z);
            if (ddx * ddx + ddz * ddz <= load_sq) {
                cells_.emplace(coord, evaluate_cell(coord, spacing, world_seed, subgraph_pipeline));
            }
        }
    }

    return cells_.size();
}

const std::vector<PcgRichPoint>*
PcgPartitionGrid::cell_points(PcgPartitionCoord coord) const noexcept {
    const auto it = cells_.find(coord);
    return it != cells_.end() ? &it->second : nullptr;
}

PcgComputeBatch PcgPartitionGrid::pack_compute_batch(PcgPartitionCoord coord,
                                                     const std::vector<PcgRichPoint>& points) {
    PcgComputeBatch batch;
    batch.coord = coord;
    batch.point_count = points.size();
    batch.pos_xyz.reserve(points.size() * 3U);
    batch.scale_density.reserve(points.size() * 2U);
    batch.seeds.reserve(points.size());
    for (const PcgRichPoint& p : points) {
        batch.pos_xyz.push_back(static_cast<float>(p.base.position.x));
        batch.pos_xyz.push_back(static_cast<float>(p.base.position.y));
        batch.pos_xyz.push_back(static_cast<float>(p.base.position.z));
        batch.scale_density.push_back(p.base.scale);
        batch.scale_density.push_back(p.base.density);
        batch.seeds.push_back(p.base.seed);
    }
    return batch;
}

}
