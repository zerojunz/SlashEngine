#include "frame_graph.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <utility>

namespace slash::render::detail {

namespace {

constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

bool contains(const std::vector<GraphResource>& list, GraphResource resource) {
    return std::ranges::find(list, resource) != list.end();
}

}

GraphResource FrameGraph::import(std::string_view name) {
    resources_.push_back({.name = std::string(name), .transient = false, .shape = {}});
    return static_cast<GraphResource>(resources_.size() - 1);
}

GraphResource FrameGraph::transient(std::string_view name, GraphShape shape) {
    resources_.push_back({.name = std::string(name), .transient = true, .shape = shape});
    return static_cast<GraphResource>(resources_.size() - 1);
}

std::uint32_t FrameGraph::add_pass(GraphPassDesc desc, GraphCallback run) {
    passes_.push_back({.desc = std::move(desc), .run = std::move(run)});
    return static_cast<std::uint32_t>(passes_.size() - 1);
}

Result<CompiledGraph> FrameGraph::compile() const {
    const std::size_t resource_count = resources_.size();
    for (const Pass& pass : passes_) {
        for (const auto* list : {&pass.desc.reads, &pass.desc.writes}) {
            for (const GraphResource resource : *list) {
                if (resource >= resource_count) {
                    return Error{ErrorCode::InvalidArgument,
                                 "frame graph pass '" + pass.desc.name +
                                     "' names a resource the graph doesn't have"};
                }
            }
        }
    }
    {
        std::vector<bool> written(resource_count, false);
        for (const Pass& pass : passes_) {
            for (const GraphResource resource : pass.desc.reads) {
                if (resources_[resource].transient && !written[resource]) {
                    return Error{ErrorCode::InvalidArgument,
                                 "frame graph pass '" + pass.desc.name + "' reads '" +
                                     resources_[resource].name + "' before any pass writes it"};
                }
            }
            for (const GraphResource resource : pass.desc.writes) {
                written[resource] = true;
            }
        }
    }

    std::vector<bool> kept(passes_.size(), false);
    std::vector<bool> needed(resource_count, false);
    for (std::size_t i = passes_.size(); i-- > 0;) {
        const GraphPassDesc& desc = passes_[i].desc;
        const bool keep =
            desc.side_effects || std::ranges::any_of(desc.writes, [&](GraphResource resource) {
                return !resources_[resource].transient || needed[resource];
            });
        if (!keep) {
            continue;
        }
        kept[i] = true;
        for (const GraphResource resource : desc.reads) {
            needed[resource] = true;
        }
    }

    CompiledGraph compiled;
    std::vector<GraphResource> group_reads;
    std::vector<GraphResource> group_writes;
    bool open_compute = false;
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        if (!kept[i]) {
            compiled.culled.push_back(static_cast<std::uint32_t>(i));
            continue;
        }
        const GraphPassDesc& desc = passes_[i].desc;
        bool joins = open_compute && desc.kind == GraphPassKind::Compute;
        if (joins) {
            const auto clashes = [&](GraphResource resource) {
                return contains(group_writes, resource);
            };
            joins = std::ranges::none_of(desc.reads, clashes) &&
                    std::ranges::none_of(desc.writes, clashes) &&
                    std::ranges::none_of(desc.writes, [&](GraphResource resource) {
                        return contains(group_reads, resource);
                    });
        }
        if (!joins) {
            if (!compiled.passes.empty()) {
                ++compiled.groups;
            }
            group_reads.clear();
            group_writes.clear();
        }
        group_reads.insert(group_reads.end(), desc.reads.begin(), desc.reads.end());
        group_writes.insert(group_writes.end(), desc.writes.begin(), desc.writes.end());
        open_compute = desc.kind == GraphPassKind::Compute;
        compiled.passes.push_back(
            {.pass = static_cast<std::uint32_t>(i), .group = compiled.groups});
    }
    if (!compiled.passes.empty()) {
        ++compiled.groups;
    }

    std::vector<std::uint32_t> first(resource_count, kNone);
    std::vector<std::uint32_t> last(resource_count, 0);
    for (const CompiledPass& at : compiled.passes) {
        const GraphPassDesc& desc = passes_[at.pass].desc;
        for (const auto* list : {&desc.reads, &desc.writes}) {
            for (const GraphResource resource : *list) {
                first[resource] = std::min(first[resource], at.group);
                last[resource] = std::max(last[resource], at.group);
            }
        }
    }
    std::vector<GraphResource> order(resource_count);
    std::iota(order.begin(), order.end(), GraphResource{0});
    std::ranges::stable_sort(order,
                             [&](GraphResource a, GraphResource b) { return first[a] < first[b]; });
    compiled.slots.assign(resource_count, kNone);
    compiled.heap_allocations.assign(resource_count, {});
    std::vector<std::uint32_t> free_after;
    struct LiveHeapBlock {
        std::uint32_t heap_index = 0U;
        std::uint64_t offset = 0U;
        std::uint64_t end = 0U;
        std::uint32_t first_group = 0U;
        std::uint32_t last_group = 0U;
    };
    std::vector<LiveHeapBlock> heap_blocks;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> active_ranges;
    std::array<std::uint64_t, 3U> heap_peaks{};
    constexpr std::uint64_t kHeapAlign = 65536ULL;
    constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();
    const auto heap_for_shape = [](const GraphShape& shape) noexcept -> std::uint32_t {
        const auto usage_bits = static_cast<std::uint8_t>((shape.key >> 56U) & 0xFFU);
        if (usage_bits == static_cast<std::uint8_t>(GraphTextureUsage::Storage)) {
            return 1U;
        }
        if (usage_bits == static_cast<std::uint8_t>(GraphTextureUsage::Depth)) {
            return 2U;
        }
        return 0U;
    };

    for (const GraphResource resource : order) {
        const Resource& made = resources_[resource];
        if (!made.transient) {
            compiled.slots[resource] = resource;
            continue;
        }
        if (first[resource] == kNone) {
            continue;
        }
        if (made.shape.bytes > kMaxU64 - compiled.transient_bytes) {
            return make_error(ErrorCode::InvalidArgument, "frame graph transient_bytes overflow");
        }
        compiled.transient_bytes += made.shape.bytes;
        std::uint32_t slot = kNone;
        for (std::uint32_t s = 0; s < compiled.allocations.size(); ++s) {
            if (compiled.allocations[s] == made.shape && free_after[s] < first[resource]) {
                slot = s;
                break;
            }
        }
        if (slot == kNone) {
            if (made.shape.bytes > kMaxU64 - compiled.allocated_bytes) {
                return make_error(ErrorCode::InvalidArgument,
                                  "frame graph allocated_bytes overflow");
            }
            slot = static_cast<std::uint32_t>(compiled.allocations.size());
            compiled.allocations.push_back(made.shape);
            free_after.push_back(0);
            compiled.allocated_bytes += made.shape.bytes;
        }
        free_after[slot] = last[resource];
        compiled.slots[resource] = slot;

        if (made.shape.bytes > 0U) {
            if (made.shape.bytes > kMaxU64 - (kHeapAlign - 1U)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "frame graph transient resource exceeds heap alignment limit");
            }
            const std::uint64_t aligned_sz =
                ((made.shape.bytes + kHeapAlign - 1U) / kHeapAlign) * kHeapAlign;
            const std::uint32_t heap_idx = heap_for_shape(made.shape);
            active_ranges.clear();
            for (const LiveHeapBlock& blk : heap_blocks) {
                if (blk.heap_index == heap_idx && blk.first_group <= last[resource] &&
                    first[resource] <= blk.last_group) {
                    active_ranges.emplace_back(blk.offset, blk.end);
                }
            }
            std::ranges::sort(active_ranges);
            std::uint64_t chosen = 0U;
            for (const auto& [r_start, r_end] : active_ranges) {
                if (chosen <= kMaxU64 - aligned_sz && chosen + aligned_sz <= r_start) {
                    break;
                }
                if (r_end > chosen) {
                    chosen = r_end;
                }
            }
            if (chosen > kMaxU64 - aligned_sz) {
                return make_error(ErrorCode::InvalidArgument,
                                  "frame graph aliased heap offset overflow");
            }
            const std::uint64_t block_end = chosen + aligned_sz;
            heap_blocks.push_back(LiveHeapBlock{
                .heap_index = heap_idx,
                .offset = chosen,
                .end = block_end,
                .first_group = first[resource],
                .last_group = last[resource],
            });
            compiled.heap_allocations[resource] = HeapAllocation{
                .heap_index = heap_idx,
                .offset_bytes = chosen,
                .size_bytes = aligned_sz,
            };
            heap_peaks[heap_idx] = std::max(heap_peaks[heap_idx], block_end);
        }
    }
    compiled.aliased_bytes = 0U;
    for (const std::uint64_t peak : heap_peaks) {
        if (peak > kMaxU64 - compiled.aliased_bytes) {
            return make_error(ErrorCode::InvalidArgument, "frame graph aliased_bytes overflow");
        }
        compiled.aliased_bytes += peak;
    }
    return compiled;
}

void FrameGraph::execute(const CompiledGraph& compiled,
                         const std::function<void(std::uint32_t group)>& begin_group,
                         const std::function<void(std::uint32_t group)>& end_group) const {
    execute_if(compiled, {}, begin_group, end_group);
}

void FrameGraph::execute_if(const CompiledGraph& compiled,
                            const std::function<bool(std::uint32_t pass)>& should_run,
                            const std::function<void(std::uint32_t group)>& begin_group,
                            const std::function<void(std::uint32_t group)>& end_group) const {
    const GraphContext context(*this, compiled.slots);
    bool group_open = false;
    std::uint32_t open_group = 0;
    for (const CompiledPass& at : compiled.passes) {
        if (should_run && !should_run(at.pass)) {
            if (group_open) {
                if (end_group) {
                    end_group(open_group);
                }
                group_open = false;
            }
            continue;
        }
        const bool compute = passes_[at.pass].desc.kind == GraphPassKind::Compute;
        if (group_open && (!compute || at.group != open_group)) {
            if (end_group) {
                end_group(open_group);
            }
            group_open = false;
        }
        if (compute && !group_open) {
            if (begin_group) {
                begin_group(at.group);
            }
            group_open = true;
            open_group = at.group;
        }
        if (passes_[at.pass].run) {
            passes_[at.pass].run(context);
        }
    }
    if (group_open && end_group) {
        end_group(open_group);
    }
}

FrameGraphReport FrameGraph::report(const CompiledGraph& compiled) const {
    FrameGraphReport report;
    report.passes.resize(passes_.size());
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        report.passes[i] = {
            .name = passes_[i].desc.name, .kind = passes_[i].desc.kind, .culled = true, .group = 0};
    }
    for (const CompiledPass& at : compiled.passes) {
        report.passes[at.pass].culled = false;
        report.passes[at.pass].group = at.group;
    }
    report.resources = static_cast<std::uint32_t>(std::ranges::count_if(
        resources_, [](const Resource& resource) { return resource.transient; }));
    report.allocations = static_cast<std::uint32_t>(compiled.allocations.size());
    report.groups = compiled.groups;
    report.transient_bytes = compiled.transient_bytes;
    report.allocated_bytes = compiled.allocated_bytes;
    report.aliased_bytes = compiled.aliased_bytes;
    return report;
}

void FrameGraphReport::add(const FrameGraphReport& other) {
    for (Pass pass : other.passes) {
        if (!pass.culled) {
            pass.group += groups;
        }
        passes.push_back(std::move(pass));
    }
    resources += other.resources;
    allocations += other.allocations;
    groups += other.groups;
    transient_bytes += other.transient_bytes;
    allocated_bytes += other.allocated_bytes;
    aliased_bytes += other.aliased_bytes;
}

}
