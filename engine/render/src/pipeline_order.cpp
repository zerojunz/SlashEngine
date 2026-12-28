#include "slash/render/pipeline_order.hpp"

#include "slash/core/assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace slash::render {

namespace {

using Adjacency = std::array<std::uint32_t, kPipelineStageCount>;

Adjacency build_builtin_edges() noexcept {
    Adjacency edges{};
    for (std::size_t v = 0; v < kPipelineStageCount; ++v) {
        const std::uint32_t deps = kPipelineStages.at(v).dependencies;
        for (std::size_t u = 0; u < kPipelineStageCount; ++u) {
            if ((deps & (std::uint32_t{1} << static_cast<std::uint32_t>(u))) != 0U) {
                edges.at(u) |= std::uint32_t{1} << static_cast<std::uint32_t>(v);
            }
        }
    }
    return edges;
}

std::vector<std::size_t> find_path(const Adjacency& edges, std::size_t start, std::size_t goal) {
    constexpr std::size_t kUnvisited = kPipelineStageCount;
    std::array<std::size_t, kPipelineStageCount> parent{};
    parent.fill(kUnvisited);
    std::array<std::size_t, kPipelineStageCount> queue{};
    std::size_t head = 0;
    std::size_t tail = 0;
    parent.at(start) = start;
    queue.at(tail++) = start;
    while (head < tail) {
        const std::size_t cur = queue.at(head++);
        if (cur == goal) {
            break;
        }
        const std::uint32_t outgoing = edges.at(cur);
        for (std::size_t next = 0; next < kPipelineStageCount; ++next) {
            if ((outgoing & (std::uint32_t{1} << static_cast<std::uint32_t>(next))) == 0U ||
                parent.at(next) != kUnvisited) {
                continue;
            }
            parent.at(next) = cur;
            queue.at(tail++) = next;
        }
    }
    if (parent.at(goal) == kUnvisited) {
        return {};
    }
    std::vector<std::size_t> path;
    for (std::size_t node = goal; node != start; node = parent.at(node)) {
        path.push_back(node);
    }
    path.push_back(start);
    std::ranges::reverse(path);
    return path;
}

std::string format_cycle_error(const Adjacency& builtin_edges, std::size_t prev, std::size_t cur,
                               const std::vector<std::size_t>& path) {
    const std::string_view prev_name = kPipelineStages.at(prev).name;
    const std::string_view cur_name = kPipelineStages.at(cur).name;
    std::string message = "cannot place \"";
    message += prev_name;
    message += "\" before \"";
    message += cur_name;
    message += "\": \"";
    message += cur_name;
    message += "\" must precede \"";
    message += prev_name;
    message += "\" (dependency path: ";
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i > 0) {
            const std::size_t from = path.at(i - 1);
            const std::size_t to = path.at(i);
            const bool is_builtin = (builtin_edges.at(from) &
                                     (std::uint32_t{1} << static_cast<std::uint32_t>(to))) != 0U;
            message += is_builtin ? " -> " : " -> [requested] ";
        }
        message += kPipelineStages.at(path.at(i)).name;
    }
    message += ")";
    return message;
}

PipelineOrder topological_sort(const Adjacency& edges) noexcept {
    std::array<std::uint32_t, kPipelineStageCount> in_degree{};
    for (std::size_t u = 0; u < kPipelineStageCount; ++u) {
        const std::uint32_t outgoing = edges.at(u);
        for (std::size_t v = 0; v < kPipelineStageCount; ++v) {
            if ((outgoing & (std::uint32_t{1} << static_cast<std::uint32_t>(v))) != 0U) {
                ++in_degree.at(v);
            }
        }
    }
    std::array<bool, kPipelineStageCount> emitted{};
    PipelineOrder out;
    std::size_t count = 0;
    for (std::size_t step = 0; step < kPipelineStageCount; ++step) {
        std::size_t pick = kPipelineStageCount;
        for (std::size_t candidate = 0; candidate < kPipelineStageCount; ++candidate) {
            if (!emitted.at(candidate) && in_degree.at(candidate) == 0U) {
                pick = candidate;
                break;
            }
        }
        SLASH_ASSERT(pick < kPipelineStageCount, "pipeline order graph is acyclic");
        emitted.at(pick) = true;
        out.stages.at(count++) = kPipelineStages.at(pick).stage;
        const std::uint32_t outgoing = edges.at(pick);
        for (std::size_t v = 0; v < kPipelineStageCount; ++v) {
            if ((outgoing & (std::uint32_t{1} << static_cast<std::uint32_t>(v))) != 0U) {
                --in_degree.at(v);
            }
        }
    }
    return out;
}

}

PipelineOrderResult resolve_pipeline_order(std::span<const std::string_view> names) {
    PipelineOrderResult result;
    if (names.empty()) {
        return result;
    }
    const Adjacency builtin_edges = build_builtin_edges();
    Adjacency edges = builtin_edges;
    std::uint32_t seen = 0;
    std::optional<std::size_t> prev;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string_view name = names[i];
        const std::optional<PipelineStage> named = pipeline_stage_named(name);
        if (!named) {
            result.errors.push_back(
                {.index = i, .message = "unknown pipeline stage \"" + std::string(name) + "\""});
            continue;
        }
        const auto cur = static_cast<std::size_t>(*named);
        const std::uint32_t bit = pipeline_stage_bit(*named);
        if ((seen & bit) != 0U) {
            result.errors.push_back(
                {.index = i, .message = "duplicate pipeline stage \"" + std::string(name) + "\""});
            continue;
        }
        seen |= bit;
        if (prev.has_value()) {
            if (const std::vector<std::size_t> path = find_path(edges, cur, *prev); !path.empty()) {
                result.errors.push_back(
                    {.index = i, .message = format_cycle_error(builtin_edges, *prev, cur, path)});
                continue;
            }
            edges.at(*prev) |= bit;
        }
        prev = cur;
    }
    if (!result.errors.empty()) {
        return result;
    }
    result.order = topological_sort(edges);
    return result;
}

}
