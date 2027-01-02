#pragma once

#include "slash/procedural/pcg.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::procedural {

using PcgAttributeValue = std::variant<float, std::int64_t, bool, Vec3, std::string>;

struct PcgRichPoint {
    PcgPoint base{}; // NOLINT(readability-redundant-member-init)
    std::map<std::string, PcgAttributeValue, std::less<>> attributes;
};

struct PcgPartitionCoord {
    std::int32_t gx = 0;
    std::int32_t gz = 0;
    std::uint8_t level = 0U;

    bool operator==(const PcgPartitionCoord&) const = default;
    auto operator<=>(const PcgPartitionCoord&) const = default;
};

struct PcgSubgraphStep {
    std::string op;
    float min_value = 0.0F;
    float max_value = 1.0F;
    float scale_factor = 1.0F;
    std::string attribute_name;
    PcgAttributeValue attribute_value{0.0F};
};

struct PcgSubgraph {
    std::string name;
    std::vector<PcgSubgraphStep> steps;
};

struct PcgComputeBatch {
    PcgPartitionCoord coord{}; // NOLINT(readability-redundant-member-init)
    std::vector<float> pos_xyz;
    std::vector<float> scale_density;
    std::vector<std::uint32_t> seeds;
    std::size_t point_count = 0U;
};

class PcgPartitionGrid {
public:
    explicit PcgPartitionGrid(float base_cell_size = 64.0F) noexcept;

    [[nodiscard]] float cell_size_for_level(std::uint8_t level) const noexcept;

    void register_subgraph(PcgSubgraph subgraph);
    [[nodiscard]] const PcgSubgraph* find_subgraph(std::string_view name) const noexcept;

    [[nodiscard]] std::vector<PcgRichPoint>
    evaluate_cell(PcgPartitionCoord coord, float spacing, std::uint32_t world_seed,
                  const std::vector<std::string>& subgraph_pipeline) const;

    std::size_t stream_cells(Vec3 viewer, float load_radius, float unload_radius,
                             std::uint8_t level, float spacing, std::uint32_t world_seed,
                             const std::vector<std::string>& subgraph_pipeline);

    [[nodiscard]] const std::vector<PcgRichPoint>*
    cell_points(PcgPartitionCoord coord) const noexcept;
    [[nodiscard]] std::size_t resident_cell_count() const noexcept { return cells_.size(); }

    [[nodiscard]] static PcgComputeBatch
    pack_compute_batch(PcgPartitionCoord coord, const std::vector<PcgRichPoint>& points);

private:
    float base_cell_size_ = 64.0F;
    std::map<std::string, PcgSubgraph, std::less<>> subgraphs_;
    std::map<PcgPartitionCoord, std::vector<PcgRichPoint>> cells_;
};

}
