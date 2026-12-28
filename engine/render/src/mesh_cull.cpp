#include "mesh_cull.hpp"

#include "compositor.hpp"

#include "slash/core/bits.hpp"

#include <algorithm>
#include <cmath>

namespace slash::render {

namespace {

struct U64 {
    std::uint32_t lo = 0;
    std::uint32_t hi = 0;
};

U64 u64_add(U64 a, U64 b) noexcept {
    const std::uint32_t lo = a.lo + b.lo;
    const std::uint32_t carry = lo < a.lo ? 1U : 0U;
    return {.lo = lo, .hi = a.hi + b.hi + carry};
}

U64 u64_mul(std::uint32_t a, std::uint32_t b) noexcept {
    const std::uint32_t a0 = a & 0xFFFFU;
    const std::uint32_t a1 = a >> 16U;
    const std::uint32_t b0 = b & 0xFFFFU;
    const std::uint32_t b1 = b >> 16U;
    const std::uint32_t p00 = a0 * b0;
    const std::uint32_t p01 = a0 * b1;
    const std::uint32_t p10 = a1 * b0;
    const std::uint32_t p11 = a1 * b1;
    const std::uint32_t mid = p01 + (p00 >> 16U);
    const std::uint32_t carry1 = mid < p01 ? 1U : 0U;
    const std::uint32_t mid2 = mid + p10;
    const std::uint32_t carry2 = mid2 < mid ? 1U : 0U;
    const std::uint32_t lo = (mid2 << 16U) | (p00 & 0xFFFFU);
    const std::uint32_t hi = p11 + (mid2 >> 16U) + ((carry1 + carry2) << 16U);
    return {.lo = lo, .hi = hi};
}

bool u64_gt(U64 a, U64 b) noexcept {
    return a.hi != b.hi ? a.hi > b.hi : a.lo > b.lo;
}

std::uint32_t isqrt_u64(U64 n) noexcept {
    std::uint32_t res = 0U;
    for (int bit = 31; bit >= 0; --bit) {
        const std::uint32_t cand = res | (1U << static_cast<std::uint32_t>(bit));
        if (!u64_gt(u64_mul(cand, cand), n)) {
            res = cand;
        }
    }
    return res;
}

bool is_finite_f32(float x) noexcept {
    return (slash::bit_cast<std::uint32_t>(x) & 0x7F800000U) != 0x7F800000U;
}

float ftz_f32(float x) noexcept {
    const auto bits = slash::bit_cast<std::uint32_t>(x);
    return (bits & 0x7F800000U) == 0U ? 0.0F : x;
}

int f32_exp(float x) noexcept {
    const auto bits = slash::bit_cast<std::uint32_t>(x);
    return static_cast<int>((bits >> 23U) & 0xFFU) - 127;
}

float f32_mant(float x) noexcept {
    const auto bits = slash::bit_cast<std::uint32_t>(x);
    return slash::bit_cast<float>((bits & 0x007FFFFFU) | 0x3F800000U);
}

float pow2_f32(int exp) noexcept {
    return slash::bit_cast<float>(static_cast<std::uint32_t>(exp + 127) << 23U);
}

float mul_pow2(float x, int exp) noexcept {
    const int e1 = std::clamp(exp, -126, 127);
    const int e2 = exp - e1;
    float v = ftz_f32(x) * pow2_f32(e1);
    if (e2 != 0) {
        v = ftz_f32(v) * pow2_f32(std::clamp(e2, -126, 127));
    }
    return ftz_f32(v);
}

}

LodView make_lod_view(const std::array<float, 16>& camera, const std::array<float, 16>& projection,
                      float width, float threshold_pixels) {
    const bool orthogonal = projection[15] != 0.0F && projection[11] == 0.0F;
    const float proj_x = std::abs(projection[0]);
    const detail::Float3 eye = detail::camera_place(camera);
    LodView view{
        .camera_pos = eye,
        .lod_scale = 0.0F,
        .orthogonal = orthogonal,
    };
    if (!is_finite_f32(eye[0]) || !is_finite_f32(eye[1]) || !is_finite_f32(eye[2])) {
        return view;
    }
    if (is_finite_f32(threshold_pixels) && is_finite_f32(width) && is_finite_f32(proj_x) &&
        threshold_pixels > 0.0F && width > 0.0F && proj_x > 0.0F) {
        const float scale = (proj_x * width) / (2.0F * threshold_pixels);
        if (is_finite_f32(scale) && scale > 0.0F) {
            view.lod_scale = ftz_f32(scale);
        }
    }
    return view;
}

std::uint32_t pick_mesh_lod(const LodView& view, const std::array<float, 16>& model,
                            const std::array<float, 3>& low, const std::array<float, 3>& high,
                            std::span<const float> lod_distances, float lod_bias,
                            std::uint32_t fixed_lod, std::uint32_t lod_count) {
    const std::uint32_t clamped_count = std::min(lod_count, kMaxMeshLods);
    if (clamped_count <= 1U) {
        return 0U;
    }
    if (fixed_lod != kAutoLod) {
        return std::min(fixed_lod, clamped_count - 1U);
    }
    const float lod_scale = ftz_f32(view.lod_scale);
    if (!is_finite_f32(lod_scale) || lod_scale <= 0.0F || lod_distances.empty()) {
        return 0U;
    }
    const float raw_d0 = lod_distances[0];
    if (!is_finite_f32(raw_d0) || raw_d0 < 0.0F) {
        return 0U;
    }
    if (!is_finite_f32(lod_bias) || lod_bias < 0.0F) {
        return 0U;
    }
    const std::uint32_t max_steps = std::min<std::uint32_t>(
        clamped_count - 1U, static_cast<std::uint32_t>(lod_distances.size()));
    const float bias = ftz_f32(lod_bias);
    if (bias == 0.0F) {
        return max_steps;
    }
    float max_s = 0.0F;
    for (std::size_t k = 0; k < 3; ++k) {
        for (std::size_t r = 0; r < 3; ++r) {
            const float c = model.at((k * 4) + r);
            if (!is_finite_f32(c)) {
                return 0U;
            }
            const float ac = ftz_f32(std::abs(c));
            if (ac > max_s) {
                max_s = ac;
            }
        }
    }
    if (max_s == 0.0F) {
        return max_steps;
    }
    const int scale_shift = 21 - f32_exp(max_s);
    U64 max_col2{};
    for (std::size_t k = 0; k < 3; ++k) {
        const auto qx = static_cast<std::uint32_t>(
            mul_pow2(ftz_f32(std::abs(model.at((k * 4) + 0))), scale_shift));
        const auto qy = static_cast<std::uint32_t>(
            mul_pow2(ftz_f32(std::abs(model.at((k * 4) + 1))), scale_shift));
        const auto qz = static_cast<std::uint32_t>(
            mul_pow2(ftz_f32(std::abs(model.at((k * 4) + 2))), scale_shift));
        const U64 len2 = u64_add(u64_add(u64_mul(qx, qx), u64_mul(qy, qy)), u64_mul(qz, qz));
        if (u64_gt(len2, max_col2)) {
            max_col2 = len2;
        }
    }
    const std::uint32_t scale_q = isqrt_u64(max_col2);
    if (scale_q == 0U) {
        return max_steps;
    }
    int coord_shift = 25;
    U64 dist2_q64{};
    if (view.orthogonal) {
        const std::uint32_t q_unit = 1U << 25U;
        dist2_q64 = u64_mul(q_unit, q_unit);
    } else {
        std::array<float, 3> t_rel{};
        std::array<std::array<float, 3>, 3> mn{};
        std::array<std::array<float, 3>, 3> mx{};
        float max_c = 0.0F;
        for (std::size_t r = 0; r < 3; ++r) {
            const float mr = model.at(12 + r);
            const float cr = view.camera_pos.at(r);
            if (!is_finite_f32(mr) || !is_finite_f32(cr)) {
                return 0U;
            }
            const float tr = ftz_f32(ftz_f32(mr) - ftz_f32(cr));
            if (!is_finite_f32(tr)) {
                return 0U;
            }
            t_rel.at(r) = tr;
            max_c = std::max(max_c, std::abs(tr));
            for (std::size_t k = 0; k < 3; ++k) {
                const float mk = model.at((k * 4) + r);
                const float lo_k = low.at(k);
                const float hi_k = high.at(k);
                if (!is_finite_f32(lo_k) || !is_finite_f32(hi_k)) {
                    return 0U;
                }
                const float fmk = ftz_f32(mk);
                const float p_lo = ftz_f32(fmk * ftz_f32(lo_k));
                const float p_hi = ftz_f32(fmk * ftz_f32(hi_k));
                if (!is_finite_f32(p_lo) || !is_finite_f32(p_hi)) {
                    return 0U;
                }
                const float a = std::min(p_lo, p_hi);
                const float b = std::max(p_lo, p_hi);
                mn.at(r).at(k) = a;
                mx.at(r).at(k) = b;
                max_c = std::max(max_c, std::max(std::abs(a), std::abs(b)));
            }
        }
        if (max_c > 0.0F) {
            coord_shift = 25 - f32_exp(max_c);
            std::array<std::uint32_t, 3> d{};
            for (std::size_t r = 0; r < 3; ++r) {
                const auto qt = static_cast<std::int32_t>(mul_pow2(t_rel.at(r), coord_shift));
                const std::int32_t wmin =
                    qt + static_cast<std::int32_t>(mul_pow2(mn.at(r)[0], coord_shift)) +
                    static_cast<std::int32_t>(mul_pow2(mn.at(r)[1], coord_shift)) +
                    static_cast<std::int32_t>(mul_pow2(mn.at(r)[2], coord_shift));
                const std::int32_t wmax =
                    qt + static_cast<std::int32_t>(mul_pow2(mx.at(r)[0], coord_shift)) +
                    static_cast<std::int32_t>(mul_pow2(mx.at(r)[1], coord_shift)) +
                    static_cast<std::int32_t>(mul_pow2(mx.at(r)[2], coord_shift));
                if (wmin > 0) {
                    d.at(r) = static_cast<std::uint32_t>(wmin);
                } else if (wmax < 0) {
                    d.at(r) = static_cast<std::uint32_t>(-wmax);
                } else {
                    d.at(r) = 0U;
                }
            }
            dist2_q64 =
                u64_add(u64_add(u64_mul(d[0], d[0]), u64_mul(d[1], d[1])), u64_mul(d[2], d[2]));
        }
    }
    const bool dist_zero = dist2_q64.lo == 0U && dist2_q64.hi == 0U;
    const auto scale_qf = static_cast<float>(scale_q);
    const float mb = f32_mant(bias);
    const int eb = f32_exp(bias);
    const float mc = f32_mant(lod_scale);
    const int ec = f32_exp(lod_scale);
    const float ms = f32_mant(scale_qf);
    const int es = f32_exp(scale_qf);
    std::uint32_t current = 0U;
    for (std::uint32_t i = 0U; i < max_steps; ++i) {
        const float raw_d = lod_distances[i];
        if (!is_finite_f32(raw_d) || raw_d < 0.0F) {
            return 0U;
        }
        const float di = ftz_f32(raw_d);
        if (di == 0.0F) {
            current = i + 1U;
            continue;
        }
        if (dist_zero) {
            break;
        }
        const float ma = f32_mant(di);
        const int ea = f32_exp(di);
        const float mant = ftz_f32(ftz_f32(ftz_f32(ma * mb) * mc) * ms);
        const int exp_total = ea + eb + ec + es + coord_shift - scale_shift;
        if (exp_total >= 30) {
            break;
        }
        if (exp_total >= -4) {
            const float lhs_f = mant * pow2_f32(exp_total);
            if (lhs_f >= 4294967296.0F) {
                break;
            }
            const auto lhs_q = static_cast<std::uint32_t>(lhs_f);
            if (u64_gt(u64_mul(lhs_q, lhs_q), dist2_q64)) {
                break;
            }
        }
        current = i + 1U;
    }
    return current;
}

namespace detail {

namespace {

float float_of(std::uint32_t word) {
    return slash::bit_cast<float>(word);
}

std::uint32_t word_of(float value) {
    return slash::bit_cast<std::uint32_t>(value);
}

}

void write_cull_record(std::span<std::uint32_t> dst, const Mat4& transform, const Bounds& bounds,
                       float lod_bias, std::uint32_t fixed_lod, bool keep) {
    for (std::size_t k = 0; k < 16; ++k) {
        dst[k] = word_of(transform.at(k));
    }
    for (std::size_t k = 0; k < 3; ++k) {
        dst[16 + k] = word_of(bounds.low.at(k));
        dst[19 + k] = word_of(bounds.high.at(k));
    }
    dst[22] = word_of(lod_bias);
    dst[23] = encode_cull_lod(fixed_lod, keep);
}

void push_cull_record(std::vector<std::uint32_t>& words, const Mat4& transform,
                      const Bounds& bounds, float lod_bias, std::uint32_t fixed_lod, bool keep) {
    const std::size_t at = words.size();
    words.resize(at + kCullRecordWords);
    write_cull_record(std::span<std::uint32_t>(words).subspan(at, kCullRecordWords), transform,
                      bounds, lod_bias, fixed_lod, keep);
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

void push_cull_lod_entry(std::vector<std::uint32_t>& words, IndexRange range, float distance) {
    words.push_back(range.first);
    words.push_back(range.count);
    words.push_back(word_of(distance));
}

bool ordinary_hzb_eligible(const Scene3D& scene, const MeshDraw& draw, bool clustered) {
    return !clustered && (draw.layers & scene.camera_layer_mask) != 0U &&
           !draw_in_mesh_pass(scene, draw.layers, draw.material.transparency) &&
           draw.material.shader == ShaderId::None &&
           draw.material.transparency != Transparency::Alpha &&
           draw.shadows != ShadowCasting::DoubleSided && draw.shadows != ShadowCasting::ShadowsOnly;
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
                    std::span<const std::array<std::uint32_t, 2>> draw_lod_meta,
                    std::span<const std::size_t> order) {
    for (const CullRun& run : runs) {
        words.push_back(run.first);
        words.push_back(run.count);
        words.push_back(run.pass);
        words.push_back(run.lod_offset);
        words.push_back(run.lod_count);
        words.push_back(run.arg_offset);
        words.push_back(run.list_offset);
    }
    for (const std::uint32_t slot : active_slots) {
        words.push_back(slot);
    }
    for (const std::array<std::uint32_t, 2>& meta : draw_lod_meta) {
        words.push_back(meta[0]);
        words.push_back(meta[1]);
    }
    for (const std::size_t draw : order) {
        words.push_back(static_cast<std::uint32_t>(draw));
    }
}

std::vector<std::uint32_t> cull_meshes(std::span<const std::uint32_t> records,
                                       std::span<const std::uint32_t> frame_data,
                                       const CullUniforms& uniforms, std::uint32_t total_list_slots,
                                       bool keep, std::span<const MeshInstanceUniforms> instances,
                                       const HzbPyramidView* hzb) {
    const std::uint32_t draws = uniforms.counts[0];
    const std::uint32_t runs = uniforms.counts[1];
    const std::uint32_t passes = uniforms.counts[2];
    const std::uint32_t lod_entries = uniforms.offsets[0];
    const std::uint32_t total_args = uniforms.offsets[1];
    const LodView lod_view{
        .camera_pos = {uniforms.camera[0], uniforms.camera[1], uniforms.camera[2]},
        .lod_scale = uniforms.camera[3],
        .orthogonal = uniforms.offsets[3] != 0U,
    };
    const std::size_t lod_entries_at = static_cast<std::size_t>(passes) * kCullPassWords;
    const std::size_t runs_at =
        lod_entries_at + (static_cast<std::size_t>(lod_entries) * kCullLodEntryWords);
    const std::size_t active_slots_at = runs_at + (static_cast<std::size_t>(runs) * kCullRunWords);
    const std::size_t draw_lod_meta_at = active_slots_at + draws;
    const std::size_t order_at = draw_lod_meta_at + (static_cast<std::size_t>(draws) * 2U);
    if (frame_data.size() < order_at) {
        return {};
    }
    const std::uint64_t total_words =
        cull_output_words_u64(draws, passes, total_args, total_list_slots);
    if (total_words > std::numeric_limits<std::size_t>::max() / sizeof(std::uint32_t)) {
        return {};
    }
    std::vector<std::uint32_t> out(static_cast<std::size_t>(total_words), 0);
    const auto flags = static_cast<std::size_t>(cull_flags_at_u64(total_args));
    const auto picked_at = static_cast<std::size_t>(cull_picked_at_u64(draws, passes, total_args));
    const auto pass2_flags_at =
        static_cast<std::size_t>(cull_pass2_flags_at_u64(draws, passes, total_args));
    std::array<float, kMaxMeshLods> dist_scratch{};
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
            const bool rec_keep = (record[23] & kCullRecordKeepBit) != 0U;
            bool vis = keep || rec_keep || box_in_view(clip, low, high, shadow);
            if (p == 0U) {
                const std::size_t meta_idx = draw_lod_meta_at + (static_cast<std::size_t>(i) * 2U);
                const std::uint32_t lod_offset = frame_data[meta_idx];
                const std::uint32_t meta_word1 = frame_data[meta_idx + 1U];
                const std::uint32_t lod_count = meta_word1 & kCullDrawLodMask;
                const bool hzb_eligible = (meta_word1 & kCullDrawHzbEligibleBit) != 0U;
                const std::uint32_t raw_lod = record[23] & kCullRecordLodMask;
                const std::uint32_t fixed_lod = raw_lod == kCullRecordAutoLod ? kAutoLod : raw_lod;
                const float lod_bias = float_of(record[22]);
                const std::uint32_t clamped_count = std::min(lod_count, kMaxMeshLods);
                const std::size_t dist_count = clamped_count > 1U ? clamped_count - 1U : 0U;
                for (std::size_t d = 0; d < dist_count; ++d) {
                    const std::size_t entry =
                        lod_entries_at + ((std::size_t{lod_offset} + d + 1U) * kCullLodEntryWords);
                    dist_scratch.at(d) = float_of(frame_data[entry + 2U]);
                }
                out.at(picked_at + i) =
                    pick_mesh_lod(lod_view, model, low, high,
                                  std::span<const float>(dist_scratch).first(dist_count), lod_bias,
                                  fixed_lod, clamped_count);
                std::uint32_t pass2_flag = 0U;
                if (!keep && !rec_keep && vis && uniforms.hzb_dims[3] == 1U && hzb_eligible &&
                    hzb != nullptr && slot < instances.size()) {
                    if (hzb_aabb_occluded(instances[slot].previous_model, uniforms.hzb_vp, low,
                                          high, *hzb)) {
                        vis = false;
                        pass2_flag = 1U;
                    }
                }
                out.at(pass2_flags_at + i) = pass2_flag;
            }
            out.at(flags + (static_cast<std::size_t>(p) * draws) + i) = vis ? 1U : 0U;
        }
    }
    const auto list = static_cast<std::size_t>(cull_list_at_u64(draws, passes, total_args));
    for (std::uint32_t run = 0; run < runs; ++run) {
        const std::size_t run_at = runs_at + (static_cast<std::size_t>(run) * kCullRunWords);
        const std::uint32_t first = frame_data[run_at];
        const std::uint32_t count = frame_data[run_at + 1];
        const std::uint32_t pass = frame_data[run_at + 2];
        const std::uint32_t lod_offset = frame_data[run_at + 3];
        const std::uint32_t lod_count = frame_data[run_at + 4];
        const std::uint32_t arg_offset = frame_data[run_at + 5];
        const std::uint32_t list_offset = frame_data[run_at + 6];
        const std::size_t pass_flags = flags + (static_cast<std::size_t>(pass) * draws);
        for (std::uint32_t l = 0; l < lod_count; ++l) {
            std::uint32_t shown = 0;
            const std::size_t lod_list = list + list_offset + (static_cast<std::size_t>(l) * count);
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint32_t draw = frame_data[order_at + first + i];
                if (out.at(pass_flags + draw) != 0U && out.at(picked_at + draw) == l) {
                    out.at(lod_list + shown) = frame_data[active_slots_at + draw];
                    ++shown;
                }
            }
            const std::size_t entry =
                lod_entries_at + ((std::size_t{lod_offset} + l) * kCullLodEntryWords);
            const std::size_t at = (std::size_t{arg_offset} + l) * kCullArgsWords;
            out.at(at) = frame_data[entry + 1U];
            out.at(at + 1U) = shown;
            out.at(at + 2U) = frame_data[entry];
        }
    }
    return out;
}

void cull_meshes_pass2(std::span<const std::uint32_t> records,
                       std::span<const std::uint32_t> frame_data, const CullUniforms& uniforms,
                       const HzbPyramidView& hzb, std::span<std::uint32_t> outputs) {
    const std::uint32_t draws = uniforms.counts[0];
    const std::uint32_t runs = uniforms.counts[1];
    const std::uint32_t passes = uniforms.counts[2];
    const std::uint32_t lod_entries = uniforms.offsets[0];
    const std::uint32_t total_args = uniforms.offsets[1];
    const std::uint32_t camera_runs = std::min(uniforms.offsets[2], runs);
    const std::size_t lod_entries_at = static_cast<std::size_t>(passes) * kCullPassWords;
    const std::size_t runs_at =
        lod_entries_at + (static_cast<std::size_t>(lod_entries) * kCullLodEntryWords);
    const std::size_t active_slots_at = runs_at + (static_cast<std::size_t>(runs) * kCullRunWords);
    const std::size_t draw_lod_meta_at = active_slots_at + draws;
    const std::size_t order_at = draw_lod_meta_at + (static_cast<std::size_t>(draws) * 2U);
    if (frame_data.size() < order_at) {
        return;
    }
    const auto flags = static_cast<std::size_t>(cull_flags_at_u64(total_args));
    const auto picked_at = static_cast<std::size_t>(cull_picked_at_u64(draws, passes, total_args));
    const auto pass2_flags_at =
        static_cast<std::size_t>(cull_pass2_flags_at_u64(draws, passes, total_args));
    const auto list = static_cast<std::size_t>(cull_list_at_u64(draws, passes, total_args));
    if (outputs.size() < list) {
        return;
    }
    if (uniforms.hzb_dims[3] == 2U) {
        for (std::uint32_t i = 0; i < draws; ++i) {
            if (outputs[pass2_flags_at + i] == 0U) {
                continue;
            }
            const std::uint32_t slot = frame_data[active_slots_at + i];
            const std::span<const std::uint32_t> record = records.subspan(
                static_cast<std::size_t>(slot) * kCullRecordWords, kCullRecordWords);
            Mat4 model{};
            for (std::size_t k = 0; k < 16; ++k) {
                model.at(k) = float_of(record[k]);
            }
            const Float3 low{float_of(record[16]), float_of(record[17]), float_of(record[18])};
            const Float3 high{float_of(record[19]), float_of(record[20]), float_of(record[21])};
            if (!hzb_aabb_occluded(model, uniforms.hzb_vp, low, high, hzb)) {
                outputs[flags + i] = 1U;
                outputs[pass2_flags_at + i] = 0U;
            }
        }
    }
    for (std::uint32_t run = 0; run < camera_runs; ++run) {
        const std::size_t run_at = runs_at + (static_cast<std::size_t>(run) * kCullRunWords);
        const std::uint32_t pass = frame_data[run_at + 2];
        if (pass != 0U) {
            continue;
        }
        const std::uint32_t first = frame_data[run_at];
        const std::uint32_t count = frame_data[run_at + 1];
        const std::uint32_t lod_offset = frame_data[run_at + 3];
        const std::uint32_t lod_count = frame_data[run_at + 4];
        const std::uint32_t arg_offset = frame_data[run_at + 5];
        const std::uint32_t list_offset = frame_data[run_at + 6];
        for (std::uint32_t l = 0; l < lod_count; ++l) {
            std::uint32_t shown = 0;
            const std::size_t lod_list = list + list_offset + (static_cast<std::size_t>(l) * count);
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint32_t draw = frame_data[order_at + first + i];
                if (outputs[flags + draw] != 0U && outputs[picked_at + draw] == l) {
                    outputs[lod_list + shown] = frame_data[active_slots_at + draw];
                    ++shown;
                }
            }
            const std::size_t entry =
                lod_entries_at + ((std::size_t{lod_offset} + l) * kCullLodEntryWords);
            const std::size_t at = (std::size_t{arg_offset} + l) * kCullArgsWords;
            outputs[at] = frame_data[entry + 1U];
            outputs[at + 1U] = shown;
            outputs[at + 2U] = frame_data[entry];
            outputs[at + 3U] = 0U;
            outputs[at + 4U] = 0U;
        }
    }
}

void push_instance(std::vector<MeshInstanceUniforms>& instances, const Mat4& transform,
                   const Material3D& material, const Mat4& previous) {
    instances.push_back(mesh_instance_uniforms(transform, material, previous));
}

std::uint32_t cull_groups(std::uint32_t count) {
    return static_cast<std::uint32_t>((std::uint64_t{count} + kCullThreads - 1U) / kCullThreads);
}

}

}
