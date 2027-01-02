
#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render::detail {

enum class GraphPassKind : std::uint8_t { Render, Compute, Copy, Cpu };

struct GraphShape {
    std::uint64_t key = 0;
    std::uint64_t bytes = 0;
    bool operator==(const GraphShape&) const = default;
};

enum class GraphTextureUsage : std::uint8_t { Color, Storage, Depth };

[[nodiscard]] constexpr GraphShape graph_texture_shape(std::uint8_t format, std::uint32_t width,
                                                       std::uint32_t height,
                                                       std::uint64_t texel_bytes,
                                                       GraphTextureUsage usage) {
    return {.key = (static_cast<std::uint64_t>(usage) << 56U) | (std::uint64_t{format} << 48U) |
                   (std::uint64_t{width} << 24U) | height,
            .bytes = std::uint64_t{width} * height * texel_bytes};
}

using GraphResource = std::uint32_t;

class FrameGraph;

class GraphContext {
public:
    GraphContext(const FrameGraph& graph, std::span<const std::uint32_t> slots)
        : graph_(graph), slots_(slots) {}
    [[nodiscard]] std::uint32_t slot(GraphResource resource) const { return slots_[resource]; }
    [[nodiscard]] const FrameGraph& graph() const { return graph_; }

private:
    const FrameGraph& graph_;
    std::span<const std::uint32_t> slots_;
};

using GraphCallback = std::function<void(const GraphContext&)>;

struct GraphPassDesc {
    std::string name;
    GraphPassKind kind = GraphPassKind::Render;
    std::vector<GraphResource> reads;
    std::vector<GraphResource> writes;
    bool side_effects = false;
};

struct CompiledPass {
    std::uint32_t pass = 0;
    std::uint32_t group = 0;
};

struct HeapAllocation {
    std::uint32_t heap_index = 0U;
    std::uint64_t offset_bytes = 0U;
    std::uint64_t size_bytes = 0U;
};

struct CompiledGraph {
    std::vector<CompiledPass> passes;
    std::vector<std::uint32_t> culled;
    std::vector<std::uint32_t> slots;
    std::vector<GraphShape> allocations;
    std::vector<HeapAllocation> heap_allocations;
    std::uint32_t groups = 0;
    std::uint64_t transient_bytes = 0;
    std::uint64_t allocated_bytes = 0;
    std::uint64_t aliased_bytes = 0;
};

struct FrameGraphReport {
    struct Pass {
        std::string name;
        GraphPassKind kind = GraphPassKind::Render;
        bool culled = false;
        std::uint32_t group = 0;
    };
    std::vector<Pass> passes;
    std::uint32_t resources = 0;
    std::uint32_t allocations = 0;
    std::uint32_t groups = 0;
    std::uint64_t transient_bytes = 0;
    std::uint64_t allocated_bytes = 0;
    std::uint64_t aliased_bytes = 0;

    void add(const FrameGraphReport& other);
};

class FrameGraph {
public:
    GraphResource import(std::string_view name);
    GraphResource transient(std::string_view name, GraphShape shape);

    std::uint32_t add_pass(GraphPassDesc desc, GraphCallback run = {});

    [[nodiscard]] std::size_t resource_count() const { return resources_.size(); }
    [[nodiscard]] bool is_transient(GraphResource resource) const {
        return resources_.at(resource).transient;
    }

    [[nodiscard]] Result<CompiledGraph> compile() const;
    void execute(const CompiledGraph& compiled,
                 const std::function<void(std::uint32_t group)>& begin_group = {},
                 const std::function<void(std::uint32_t group)>& end_group = {}) const;
    void execute_if(const CompiledGraph& compiled,
                    const std::function<bool(std::uint32_t pass)>& should_run,
                    const std::function<void(std::uint32_t group)>& begin_group = {},
                    const std::function<void(std::uint32_t group)>& end_group = {}) const;
    [[nodiscard]] FrameGraphReport report(const CompiledGraph& compiled) const;

private:
    struct Resource {
        std::string name;
        bool transient = false;
        GraphShape shape;
    };
    struct Pass {
        GraphPassDesc desc;
        GraphCallback run;
    };
    std::vector<Resource> resources_;
    std::vector<Pass> passes_;
};

template <typename Handle>
class TransientPool {
public:
    static constexpr std::uint64_t kTransientFrames = 3;

    template <typename Make>
    Result<void> prepare(const GraphShape& shape, const Make& make) {
        for (const Entry& entry : entries_) {
            if (entry.shape == shape) {
                return {};
            }
        }
        Result<Handle> made = make(shape);
        if (!made) {
            return made.error();
        }
        entries_.push_back({.shape = shape, .handle = made.value(), .used = frame_});
        return {};
    }

    template <typename Make, typename Drop>
    Result<std::vector<Handle>> acquire(const CompiledGraph& compiled, const Make& make,
                                        const Drop& /*drop*/) {
        std::vector<bool> taken(entries_.size(), false);
        std::vector<Handle> handles;
        handles.reserve(compiled.allocations.size());
        for (const GraphShape& shape : compiled.allocations) {
            std::size_t found = entries_.size();
            for (std::size_t i = 0; i < entries_.size(); ++i) {
                if (!taken[i] && entries_[i].shape == shape) {
                    found = i;
                    break;
                }
            }
            if (found == entries_.size()) {
                Result<Handle> made = make(shape);
                if (!made.ok()) {
                    return made.error();
                }
                entries_.push_back({.shape = shape, .handle = made.value(), .used = frame_});
                taken.push_back(false);
            }
            taken[found] = true;
            entries_[found].used = frame_;
            handles.push_back(entries_[found].handle);
        }
        return handles;
    }

    template <typename Drop>
    void next_frame(const Drop& drop) {
        ++frame_;
        std::erase_if(entries_, [&](const Entry& entry) {
            if (frame_ - entry.used < kTransientFrames) {
                return false;
            }
            drop(entry.handle);
            return true;
        });
    }

    template <typename Drop>
    void clear(const Drop& drop) {
        for (const Entry& entry : entries_) {
            drop(entry.handle);
        }
        entries_.clear();
    }

    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t total = 0;
        for (const Entry& entry : entries_) {
            total += entry.shape.bytes;
        }
        return total;
    }

    [[nodiscard]] std::uint64_t frame_bytes() const {
        std::uint64_t total = 0;
        for (const Entry& entry : entries_) {
            if (entry.used == frame_) {
                total += entry.shape.bytes;
            }
        }
        return total;
    }

private:
    struct Entry {
        GraphShape shape;
        Handle handle{};
        std::uint64_t used = 0;
    };
    std::vector<Entry> entries_;
    std::uint64_t frame_ = 0;
};

}
