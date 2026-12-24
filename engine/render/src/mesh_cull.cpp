#include "mesh_cull.hpp"

#include "slash/core/bits.hpp"

#include <algorithm>
#include <cmath>

namespace slash::render::detail {

namespace {

float float_of(std::uint32_t word) {
    return slash::bit_cast<float>(word);
}

std::uint32_t word_of(float value) {
    return slash::bit_cast<std::uint32_t>(value);
}

}

void write_cull_record(std::span<std::uint32_t> dst, const Mat4& transform, const Bounds& bounds,
                       IndexRange range, bool keep) {
    for (std::size_t k = 0; k < 16; ++k) {
        dst[k] = word_of(transform.at(k));
    }
    const Float3 low = keep ? Float3{1.0F, 1.0F, 1.0F} : bounds.low;
    const Float3 high = keep ? Float3{-1.0F, -1.0F, -1.0F} : bounds.high;
    for (std::size_t k = 0; k < 3; ++k) {
        dst[16 + k] = word_of(low.at(k));
        dst[19 + k] = word_of(high.at(k));
    }
    dst[22] = range.first;
    dst[23] = range.count;
}

void push_cull_record(std::vector<std::uint32_t>& words, const Mat4& transform,
                      const Bounds& bounds, IndexRange range, bool keep) {
    const std::size_t at = words.size();
    words.resize(at + kCullRecordWords);
    write_cull_record(std::span<std::uint32_t>(words).subspan(at, kCullRecordWords), transform,
                      bounds, range, keep);
}

void push_cull_pass(std::vector<std::uint32_t>& words, const Mat4& view_projection, bool shadow) {
    for (const float value : view_projection) {
        words.push_back(word_of(value));
    }
    words.push_back(shadow ? kCullPassShadow : 0U);
    words.push_back(0U);
    words.push_back(0U);
    words.push_back(0U);
}

bool box_in_view(const Mat4& clip, const Float3& low, const Float3& high, bool shadow) {
    if (low[0] > high[0] || low[1] > high[1] || low[2] > high[2]) {
        return true;
    }
    std::array<bool, 6> past{true, true, true, true, true, true};
    for (std::uint32_t corner = 0; corner < 8; ++corner) {
        const float x = (corner & 1U) != 0 ? high[0] : low[0];
        const float y = (corner & 2U) != 0 ? high[1] : low[1];
        const float z = (corner & 4U) != 0 ? high[2] : low[2];
        std::array<float, 4> c{};
        for (std::size_t row = 0; row < 4; ++row) {
            c.at(row) = (clip.at(row) * x) + (clip.at(4 + row) * y) + (clip.at(8 + row) * z) +
                        clip.at(12 + row);
        }
        const float margin = shadow ? 0.0F : kCullMargin * std::abs(c[3]);
        past[0] = past[0] && c[0] < -c[3] - margin;
        past[1] = past[1] && c[0] > c[3] + margin;
        past[2] = past[2] && c[1] < -c[3] - margin;
        past[3] = past[3] && c[1] > c[3] + margin;
        past[4] = past[4] && (!shadow && c[2] > c[3] + margin);
        past[5] = past[5] && c[2] < -margin;
    }
    return std::ranges::none_of(past, [](bool edge) { return edge; });
}

void push_cull_runs(std::vector<std::uint32_t>& words, std::span<const CullRun> runs,
                    std::span<const std::uint32_t> active_slots,
                    std::span<const std::size_t> order) {
    for (const CullRun& run : runs) {
        words.push_back(run.first);
        words.push_back(run.count);
        words.push_back(run.pass);
    }
    for (const std::uint32_t slot : active_slots) {
        words.push_back(slot);
    }
    for (const std::size_t draw : order) {
        words.push_back(static_cast<std::uint32_t>(draw));
    }
}

std::vector<std::uint32_t> cull_meshes(std::span<const std::uint32_t> records,
                                       std::span<const std::uint32_t> frame_data,
                                       std::uint32_t draws, std::uint32_t passes,
                                       std::uint32_t runs, bool keep) {
    const std::size_t runs_at = static_cast<std::size_t>(passes) * kCullPassWords;
    const std::size_t active_slots_at = runs_at + (static_cast<std::size_t>(runs) * kCullRunWords);
    const std::size_t order_at = active_slots_at + draws;
    if (frame_data.size() < order_at) {
        return {};
    }
    const std::uint64_t places = frame_data.size() - order_at;
    const std::uint64_t total_words =
        cull_output_words_u64(draws, passes, runs, static_cast<std::uint32_t>(places));
    if (places > std::numeric_limits<std::uint32_t>::max() ||
        total_words > std::numeric_limits<std::size_t>::max() / sizeof(std::uint32_t)) {
        return {};
    }
    std::vector<std::uint32_t> out(static_cast<std::size_t>(total_words), 0);
    const auto flags = static_cast<std::size_t>(cull_flags_at_u64(runs));
    for (std::uint32_t p = 0; p < passes; ++p) {
        const std::span<const std::uint32_t> pass_words =
            frame_data.subspan(static_cast<std::size_t>(p) * kCullPassWords, kCullPassWords);
        Mat4 view_projection{};
        for (std::size_t k = 0; k < 16; ++k) {
            view_projection.at(k) = float_of(pass_words[k]);
        }
        const bool shadow = (pass_words[16] & kCullPassShadow) != 0U;
        for (std::uint32_t i = 0; i < draws; ++i) {
            const std::uint32_t slot = frame_data[active_slots_at + i];
            const std::span<const std::uint32_t> record = records.subspan(
                static_cast<std::size_t>(slot) * kCullRecordWords, kCullRecordWords);
            Mat4 model{};
            for (std::size_t k = 0; k < 16; ++k) {
                model.at(k) = float_of(record[k]);
            }
            const Mat4 clip = multiply(view_projection, model);
            const Float3 low{float_of(record[16]), float_of(record[17]), float_of(record[18])};
            const Float3 high{float_of(record[19]), float_of(record[20]), float_of(record[21])};
            out.at(flags + (static_cast<std::size_t>(p) * draws) + i) =
                keep || box_in_view(clip, low, high, shadow) ? 1U : 0U;
        }
    }
    const auto list = static_cast<std::size_t>(cull_list_at_u64(draws, passes, runs));
    for (std::uint32_t run = 0; run < runs; ++run) {
        const std::size_t run_at = runs_at + (static_cast<std::size_t>(run) * kCullRunWords);
        const std::uint32_t first = frame_data[run_at];
        const std::uint32_t count = frame_data[run_at + 1];
        const std::uint32_t pass = frame_data[run_at + 2];
        if (count == 0U) {
            continue;
        }
        const std::size_t pass_flags = flags + (static_cast<std::size_t>(pass) * draws);
        std::uint32_t shown = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t draw = frame_data[order_at + first + i];
            if (out.at(pass_flags + draw) != 0) {
                out.at(list + first + shown) = frame_data[active_slots_at + draw];
                ++shown;
            }
        }
        const std::uint32_t lead_draw = frame_data[order_at + first];
        const std::uint32_t lead_slot = frame_data[active_slots_at + lead_draw];
        const std::size_t lead = static_cast<std::size_t>(lead_slot) * kCullRecordWords;
        const std::size_t at = static_cast<std::size_t>(run) * kCullArgsWords;
        out.at(at) = records[lead + 23];
        out.at(at + 1) = shown;
        out.at(at + 2) = records[lead + 22];
    }
    return out;
}

void push_instance(std::vector<MeshInstanceUniforms>& instances, const Mat4& transform,
                   const Material3D& material, const Mat4& previous) {
    instances.push_back(mesh_instance_uniforms(transform, material, previous));
}

std::uint32_t cull_groups(std::uint32_t count) {
    return static_cast<std::uint32_t>((std::uint64_t{count} + kCullThreads - 1U) / kCullThreads);
}

}
