#pragma once

#include "slash/canvas/tilemap.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slash::canvas::detail {

struct LegendTable {
    std::map<std::string, std::optional<TileRef>, std::less<>> keys;
    std::size_t key_length = 1;
    bool lengths_ok = true;
};

void prepare_legend(const world::TileLayer2D& layer, const TileSet& set, LegendTable& table,
                    std::vector<json::ValidationError>& errors, bool first_only);

void decode_row(const world::TileLayer2D& layer, const LegendTable& table, std::size_t row_index,
                std::vector<std::pair<int, TileRef>>* row_cells,
                std::vector<json::ValidationError>& errors);

}
