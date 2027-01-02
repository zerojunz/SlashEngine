#include "slash/world/painted_skin.hpp"

#include "slash/core/hash.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string_view>
#include <vector>

namespace slash::world {

namespace {

constexpr std::uint8_t kRegForehead = 0;
constexpr std::uint8_t kRegBrowRidge = 1;
constexpr std::uint8_t kRegTemples = 2;
constexpr std::uint8_t kRegEyes = 3;
constexpr std::uint8_t kRegNose = 4;
constexpr std::uint8_t kRegCheeks = 5;
constexpr std::uint8_t kRegMouth = 6;
constexpr std::uint8_t kRegJaw = 7;
constexpr std::uint8_t kRegChin = 8;
constexpr std::uint8_t kRegEars = 9;
constexpr std::uint8_t kRegNeck = 10;

constexpr float kScatterMaxScale = 1.3F;
constexpr float kLn2 = std::numbers::ln2_v<float>;
constexpr float kPi = std::numbers::pi_v<float>;

float power_f(float base, float exponent) {
    if (!(base > 0.0F)) {
        return 0.0F;
    }
    return slash::exp(exponent * slash::ln(base));
}

float clamp01(float v) {
    return std::clamp(v, 0.0F, 1.0F);
}

std::uint8_t to_byte(float v) {
    return static_cast<std::uint8_t>(std::lround(clamp01(v) * 255.0F));
}

float linear_to_srgb_f(float c) {
    const float v = clamp01(c);
    if (v <= 0.0031308F) {
        return v * 12.92F;
    }
    return (1.055F * power_f(v, 1.0F / 2.4F)) - 0.055F;
}

float srgb_to_linear_f(float c) {
    const float v = clamp01(c);
    if (v <= 0.04045F) {
        return v / 12.92F;
    }
    return power_f((v + 0.055F) / 1.055F, 2.4F);
}

float hash_unit(std::int32_t x, std::int32_t y, std::int32_t z, std::uint32_t seed) {
    std::uint32_t h = lowbias32(static_cast<std::uint32_t>(x) ^ seed);
    h = lowbias32(h ^ static_cast<std::uint32_t>(y));
    h = lowbias32(h ^ static_cast<std::uint32_t>(z));
    return static_cast<float>(h >> 8U) * (1.0F / 16777216.0F);
}

float value_noise_3d(float x, float y, float z, std::uint32_t seed) {
    const auto ix = static_cast<std::int32_t>(std::floor(x));
    const auto iy = static_cast<std::int32_t>(std::floor(y));
    const auto iz = static_cast<std::int32_t>(std::floor(z));
    const float fx = x - static_cast<float>(ix);
    const float fy = y - static_cast<float>(iy);
    const float fz = z - static_cast<float>(iz);
    const float sx = fx * fx * (3.0F - (2.0F * fx));
    const float sy = fy * fy * (3.0F - (2.0F * fy));
    const float sz = fz * fz * (3.0F - (2.0F * fz));
    const auto lerp = [](float a, float b, float t) { return a + ((b - a) * t); };
    const float c000 = hash_unit(ix, iy, iz, seed);
    const float c100 = hash_unit(ix + 1, iy, iz, seed);
    const float c010 = hash_unit(ix, iy + 1, iz, seed);
    const float c110 = hash_unit(ix + 1, iy + 1, iz, seed);
    const float c001 = hash_unit(ix, iy, iz + 1, seed);
    const float c101 = hash_unit(ix + 1, iy, iz + 1, seed);
    const float c011 = hash_unit(ix, iy + 1, iz + 1, seed);
    const float c111 = hash_unit(ix + 1, iy + 1, iz + 1, seed);
    const float x00 = lerp(c000, c100, sx);
    const float x10 = lerp(c010, c110, sx);
    const float x01 = lerp(c001, c101, sx);
    const float x11 = lerp(c011, c111, sx);
    return lerp(lerp(x00, x10, sy), lerp(x01, x11, sy), sz);
}

struct PoreSpec {
    float radius_mm = 0.0F;
    float spacing_mm = 0.0F;
};

PoreSpec default_pore_spec(std::uint8_t region) {
    switch (region) {
    case kRegNose:
        return {.radius_mm = 0.25F, .spacing_mm = 0.60F};
    case kRegChin:
        return {.radius_mm = 0.18F, .spacing_mm = 0.55F};
    case kRegForehead:
    case kRegBrowRidge:
    case kRegTemples:
        return {.radius_mm = 0.15F, .spacing_mm = 0.50F};
    case kRegCheeks:
    case kRegJaw:
        return {.radius_mm = 0.12F, .spacing_mm = 0.45F};
    case kRegNeck:
    case kRegEars:
        return {.radius_mm = 0.08F, .spacing_mm = 0.40F};
    case kRegEyes:
        return {.radius_mm = 0.05F, .spacing_mm = 0.30F};
    case kRegMouth:
    default:
        return {.radius_mm = 0.0F, .spacing_mm = 0.0F};
    }
}

float default_region_roughness(std::uint8_t region) {
    switch (region) {
    case kRegForehead:
    case kRegBrowRidge:
    case kRegNose:
    case kRegChin:
        return 0.36F;
    case kRegCheeks:
    case kRegTemples:
    case kRegJaw:
        return 0.48F;
    case kRegMouth:
        return 0.25F;
    case kRegEyes:
        return 0.40F;
    default:
        return 0.44F;
    }
}

float default_region_scatter(std::uint8_t region) {
    switch (region) {
    case kRegNose:
    case kRegEars:
        return 1.3F;
    case kRegForehead:
    case kRegBrowRidge:
        return 0.8F;
    default:
        return 1.0F;
    }
}

float beard_strength(std::string_view beard) {
    if (beard == "stubble") {
        return 0.35F;
    }
    if (beard == "short") {
        return 0.6F;
    }
    if (beard == "full" || beard == "long") {
        return 0.85F;
    }
    if (beard == "goatee" || beard == "mustache") {
        return 0.5F;
    }
    return 0.0F;
}

float smoothstep_f(float e0, float e1, float x) {
    const float t = clamp01((x - e0) / std::max(e1 - e0, 1e-6F));
    return t * t * (3.0F - (2.0F * t));
}

struct PlacedStandardMark {
    const FaceMark* mark = nullptr;
    Vec3 center_mm;
    float radius_mm = 3.0F;
    float half_len_mm = 0.0F;
    float cos_a = 1.0F;
    float sin_a = 0.0F;
    Vec3 color_linear;
};

struct MarkHit {
    float cover = 0.0F;
    Vec3 color_linear;
    float height_mm = 0.0F;
    float roughness = -1.0F;
};

MarkHit eval_standard_mark(const PlacedStandardMark& pm, const Vec3& pos_mm,
                           std::uint32_t base_seed) {
    MarkHit out;
    const FaceMark& mark = *pm.mark;
    const auto dx = static_cast<float>(pos_mm.x - pm.center_mm.x);
    const auto dy = static_cast<float>(pos_mm.y - pm.center_mm.y);
    const auto dz = static_cast<float>(pos_mm.z - pm.center_mm.z);
    const float dist3 = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
    const float max_reach = std::max(pm.radius_mm, pm.half_len_mm + pm.radius_mm) * 2.2F;
    if (dist3 > max_reach) {
        return out;
    }
    const float lx = (dx * pm.cos_a) + (dy * pm.sin_a);
    const float ly = (-dx * pm.sin_a) + (dy * pm.cos_a);
    const float r = std::sqrt((lx * lx) + (ly * ly) + (dz * dz * 0.25F));
    const float amount = clamp01(mark.amount);
    const float age = clamp01(mark.age);
    const float s = pm.radius_mm;
    const float edge = std::max(0.25F, s * 0.2F);
    out.color_linear = pm.color_linear;

    if (mark.kind == "mole") {
        out.cover = amount * (1.0F - smoothstep_f(s * 0.7F, s * 0.7F + edge, r));
        out.height_mm = 0.35F * amount * slash::exp(-(r * r) / std::max(s * s * 0.5F, 1e-4F));
    } else if (mark.kind == "freckles") {
        const float inside = 1.0F - smoothstep_f(s * 0.6F, s, r);
        if (inside > 0.0F) {
            constexpr float kCell = 2.5F;
            const auto cx = static_cast<std::int32_t>(std::floor(lx / kCell));
            const auto cy = static_cast<std::int32_t>(std::floor(ly / kCell));
            float dot = 0.0F;
            const std::uint32_t seed = mark.seed != 0U ? mark.seed : (base_seed ^ 0x51F3U);
            for (std::int32_t i = -1; i <= 1; ++i) {
                for (std::int32_t j = -1; j <= 1; ++j) {
                    const std::int32_t gx = cx + i;
                    const std::int32_t gy = cy + j;
                    if (hash_unit(gx, gy, 0, seed) > 0.25F + (0.6F * amount)) {
                        continue;
                    }
                    const float ax = (static_cast<float>(gx) + hash_unit(gx, gy, 1, seed)) * kCell;
                    const float ay = (static_cast<float>(gy) + hash_unit(gx, gy, 2, seed)) * kCell;
                    const float rad = 0.5F + (0.45F * hash_unit(gx, gy, 3, seed));
                    const float qd = std::sqrt(((lx - ax) * (lx - ax)) + ((ly - ay) * (ly - ay)));
                    dot = std::max(dot, 1.0F - smoothstep_f(rad * 0.6F, rad + 0.2F, qd));
                }
            }
            out.cover = 0.75F * inside * dot;
        }
    } else if (mark.kind == "scar" || mark.kind == "wound") {
        const float t = std::clamp(lx, -pm.half_len_mm, pm.half_len_mm);
        const float taper = pm.half_len_mm > 0.0F ? (t / pm.half_len_mm) : 0.0F;
        const float w = s * (1.0F - (0.65F * taper * taper));
        const float dist = std::sqrt(((lx - t) * (lx - t)) + (ly * ly) + (dz * dz * 0.25F));
        const float on = std::abs(lx) <= pm.half_len_mm + w
                             ? (1.0F - smoothstep_f(w * 0.6F, w + edge, dist))
                             : 0.0F;
        out.cover = amount * 0.85F * on;
        out.height_mm = (mark.kind == "scar" ? 0.4F : -0.5F) * amount * (1.0F - (age * 0.5F)) * on;
        if (mark.kind == "scar") {
            out.roughness = 0.35F;
        } else {
            out.roughness = age > 0.5F ? 0.75F : 0.18F;
        }
    } else {
        const float n = value_noise_3d(
            static_cast<float>(pos_mm.x) * 0.15F, static_cast<float>(pos_mm.y) * 0.15F,
            static_cast<float>(pos_mm.z) * 0.15F, mark.seed ^ base_seed ^ 0x91D3U);
        const float q = r / std::max(s * (0.8F + (0.4F * n)), 1e-4F);
        out.cover = amount * 0.75F * (1.0F - smoothstep_f(0.65F, 1.05F, q));
    }
    return out;
}

}

Vec3 skin_reflectance(const SkinLayers& layers) {
    constexpr std::array<float, 3> kOxyHb{2.0F, 230.0F, 340.0F};
    constexpr std::array<float, 3> kDeoxyHb{20.1F, 284.0F, 556.0F};
    struct SpectralTable {
        std::array<float, 3> mu_base{};
        std::array<float, 3> mu_eu{};
        std::array<float, 3> mu_pheo{};
        std::array<float, 3> mu_sp{};
    };
    static const SpectralTable kSpec = [] {
        constexpr std::array<float, 3> kLambda{650.0F, 550.0F, 450.0F};
        const float eu_550 = 6.6e11F * power_f(550.0F, -3.33F);
        const float pheo_550 = 2.9e15F * power_f(550.0F, -4.75F);
        const float pheo_norm = eu_550 / std::max(pheo_550, 1e-6F);
        SpectralTable t;
        for (std::size_t i = 0; i < 3U; ++i) {
            const float lam = kLambda[i];
            t.mu_base[i] = 0.244F + (85.3F * slash::exp(-(lam - 154.0F) / 66.2F));
            t.mu_eu[i] = 6.6e11F * power_f(lam, -3.33F);
            t.mu_pheo[i] = 2.9e15F * power_f(lam, -4.75F) * pheo_norm;
            t.mu_sp[i] = (2.0e5F * power_f(lam, -1.5F)) + (2.0e12F * power_f(lam, -4.0F));
        }
        return t;
    }();

    const float melanin = clamp01(layers.melanin);
    const float eumelanin = clamp01(layers.eumelanin);
    const float blood = clamp01(layers.blood);
    const float oxygen = clamp01(layers.oxygen);
    const float epi_cm = std::max(layers.epidermis_mm, 0.0F) * 0.1F;
    const float f_mel = 0.43F * melanin;
    const float f_blood = 0.05F * blood;

    std::array<float, 3> out{};
    for (std::size_t i = 0; i < 3U; ++i) {
        const float mu_base = kSpec.mu_base[i];
        const float mu_mel = (eumelanin * kSpec.mu_eu[i]) + ((1.0F - eumelanin) * kSpec.mu_pheo[i]);
        const float mu_epi = (f_mel * mu_mel) + ((1.0F - f_mel) * mu_base);
        const float t_epi = slash::exp(-mu_epi * epi_cm);
        const float t_epi_sq = t_epi * t_epi;

        const float mu_hb = (oxygen * kOxyHb[i]) + ((1.0F - oxygen) * kDeoxyHb[i]);
        const float mu_derm = (f_blood * mu_hb) + ((1.0F - f_blood) * mu_base);
        const float ks = mu_derm / std::max(kSpec.mu_sp[i], 1e-6F);
        const float r_inf = 1.0F + ks - std::sqrt((ks * ks) + (2.0F * ks));
        out[i] = clamp01(t_epi_sq * r_inf);
    }
    return {static_cast<real_t>(out[0]), static_cast<real_t>(out[1]), static_cast<real_t>(out[2])};
}

FaceTone estimate_tone(Vec3 mean_linear_albedo) {
    const std::array<double, 3> target{
        std::clamp(static_cast<double>(mean_linear_albedo.x), 1e-4, 1.0),
        std::clamp(static_cast<double>(mean_linear_albedo.y), 1e-4, 1.0),
        std::clamp(static_cast<double>(mean_linear_albedo.z), 1e-4, 1.0)};
    double m = 0.35;
    double b = 0.5;
    constexpr double kEu = 0.7;
    constexpr double kEps = 1e-4;
    const auto eval = [&](double mel, double bld) -> std::array<double, 3> {
        const Vec3 r = skin_reflectance({.melanin = static_cast<float>(mel),
                                         .eumelanin = static_cast<float>(kEu),
                                         .blood = static_cast<float>(bld)});
        return {static_cast<double>(r.x), static_cast<double>(r.y), static_cast<double>(r.z)};
    };
    const auto loss_of = [&](double mel, double bld) {
        const auto r = eval(mel, bld);
        double s = 0.0;
        for (std::size_t c = 0; c < 3U; ++c) {
            const double d = r[c] - target[c];
            s += d * d;
        }
        return s;
    };

    for (int iter = 0; iter < 30; ++iter) {
        const auto r0 = eval(m, b);
        const double m_probe = (m + kEps <= 1.0) ? (m + kEps) : (m - kEps);
        const double b_probe = (b + kEps <= 1.0) ? (b + kEps) : (b - kEps);
        const auto rm = eval(m_probe, b);
        const auto rb = eval(m, b_probe);
        const double dm_step = m_probe - m;
        const double db_step = b_probe - b;
        double j00 = 0.0;
        double j01 = 0.0;
        double j11 = 0.0;
        double g0 = 0.0;
        double g1 = 0.0;
        for (std::size_t c = 0; c < 3U; ++c) {
            const double res = r0[c] - target[c];
            const double dmel = std::abs(dm_step) > 0.0 ? ((rm[c] - r0[c]) / dm_step) : 0.0;
            const double dbld = std::abs(db_step) > 0.0 ? ((rb[c] - r0[c]) / db_step) : 0.0;
            j00 += dmel * dmel;
            j01 += dmel * dbld;
            j11 += dbld * dbld;
            g0 += dmel * res;
            g1 += dbld * res;
        }
        const double a00 = j00 + 1e-6;
        const double a11 = j11 + 1e-6;
        const double det = (a00 * a11) - (j01 * j01);
        if (std::abs(det) < 1e-18) {
            break;
        }
        const double step_m = -((a11 * g0) - (j01 * g1)) / det;
        const double step_b = -((-j01 * g0) + (a00 * g1)) / det;
        const double cur_loss = loss_of(m, b);
        double alpha = 1.0;
        bool moved = false;
        for (int ls = 0; ls < 8; ++ls) {
            const double cm = std::clamp(m + (alpha * step_m), 0.0, 1.0);
            const double cb = std::clamp(b + (alpha * step_b), 0.0, 1.0);
            if (loss_of(cm, cb) < cur_loss) {
                m = cm;
                b = cb;
                moved = true;
                break;
            }
            alpha *= 0.5;
        }
        if (!moved) {
            break;
        }
    }
    return {.melanin = static_cast<float>(m), .eumelanin = 0.7F, .blood = static_cast<float>(b)};
}

SkinLayers skin_layers(const FaceTone& tone, std::uint8_t region, float age, std::string_view beard,
                       float beard_mask) {
    SkinLayers out;
    out.melanin = clamp01(tone.melanin);
    out.eumelanin = clamp01(tone.eumelanin);
    out.blood = clamp01(tone.blood);
    const float age_delta = (std::clamp(age, 10.0F, 100.0F) - 35.0F) / 65.0F;
    out.epidermis_mm = std::clamp(0.10F - (0.015F * age_delta), 0.07F, 0.13F);

    if (region == kRegCheeks || region == kRegNose || region == kRegEars) {
        out.blood = clamp01(out.blood * 1.4F);
    } else if (region == kRegEyes) {
        out.melanin = clamp01(out.melanin * 1.15F);
    } else if (region == kRegMouth) {
        out.blood = clamp01(out.blood * 1.6F + 0.15F);
        out.epidermis_mm = 0.06F;
    }
    if (beard_mask > 0.0F) {
        const float b = beard_strength(beard) * clamp01(beard_mask);
        if (b > 0.0F) {
            out.melanin = clamp01(out.melanin + (0.12F * b));
            out.eumelanin = clamp01(out.eumelanin + (0.2F * b));
            out.oxygen = std::clamp(out.oxygen - (0.25F * b), 0.35F, 0.85F);
        }
    }
    return out;
}

std::optional<std::string_view> mark_standard_landmark(std::string_view procedural_landmark) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 27> kMarkLandmarks{
        {{"crown", "vertex"},
         {"forehead", "brow_l_0"},
         {"glabella", "nose_bridge_0"},
         {"brow_left", "brow_l_2"},
         {"brow_right", "brow_r_2"},
         {"eye_left", "eye_l_0"},
         {"eye_right", "eye_r_0"},
         {"temple_left", "brow_l_4"},
         {"temple_right", "brow_r_4"},
         {"nose_bridge", "nose_bridge_1"},
         {"nose_tip", "nose_bridge_3"},
         {"nostril_left", "nose_base_4"},
         {"nostril_right", "nose_base_0"},
         {"cheekbone_left", "jaw_15"},
         {"cheekbone_right", "jaw_01"},
         {"cheek_left", "jaw_14"},
         {"cheek_right", "jaw_02"},
         {"upper_lip", "lip_outer_3"},
         {"lower_lip", "lip_outer_9"},
         {"mouth_corner_left", "lip_outer_6"},
         {"mouth_corner_right", "lip_outer_0"},
         {"chin", "jaw_08"},
         {"jaw_left", "jaw_12"},
         {"jaw_right", "jaw_04"},
         {"ear_left", "tragus_l"},
         {"ear_right", "tragus_r"},
         {"back", "inion"}}};
    for (const auto& [src, dst] : kMarkLandmarks) {
        if (src == procedural_landmark) {
            return dst;
        }
    }
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 12> kMarkAliases{
        {{"left_brow", "brow_l_2"},
         {"right_brow", "brow_r_2"},
         {"left_eye", "eye_l_0"},
         {"right_eye", "eye_r_0"},
         {"left_temple", "brow_l_4"},
         {"right_temple", "brow_r_4"},
         {"left_cheek", "jaw_14"},
         {"right_cheek", "jaw_02"},
         {"left_jaw", "jaw_12"},
         {"right_jaw", "jaw_04"},
         {"left_ear", "tragus_l"},
         {"right_ear", "tragus_r"}}};
    for (const auto& [src, dst] : kMarkAliases) {
        if (src == procedural_landmark) {
            return dst;
        }
    }
    return std::nullopt;
}

PaintedSkin paint_skin(const SkinCanvas& canvas, const CharacterFace& face, jobs::Pool* pool,
                       std::span<const std::pair<std::uint8_t, SkinRegionTargets>> targets) {
    PaintedSkin out;
    if (canvas.size <= 0 || canvas.texels.size() != static_cast<std::size_t>(canvas.size) *
                                                        static_cast<std::size_t>(canvas.size)) {
        return out;
    }
    const auto sz = static_cast<std::uint32_t>(canvas.size);
    const std::size_t count = static_cast<std::size_t>(sz) * sz;
    const auto alloc_img = [&](render::Image& img) {
        img.width = sz;
        img.height = sz;
        img.pixels.assign(count * 4U, 0U);
    };
    alloc_img(out.albedo);
    alloc_img(out.normal);
    alloc_img(out.roughness);
    alloc_img(out.cavity);
    alloc_img(out.scatter);

    std::array<std::optional<SkinRegionTargets>, 16> target_map;
    for (const auto& [reg, tgt] : targets) {
        if (reg < target_map.size()) {
            target_map[reg] = tgt;
        }
    }

    const float age = std::clamp(face.age, 10.0F, 100.0F);
    const float age_pore_mult = std::max(0.5F, 1.0F + (0.006F * (age - 35.0F)));
    const float age_line_mult = std::clamp((age - 25.0F) / 40.0F, 0.0F, 1.5F);
    const float base_blotch = face.skin.blotches >= 0.0F ? clamp01(face.skin.blotches) : 0.25F;
    const float blotch_strength = base_blotch * (0.5F + (age / 70.0F));
    const float pore_strength = face.skin.pores >= 0.0F ? clamp01(face.skin.pores) : 1.0F;
    const float wrinkle_mult = 1.0F + std::max(face.skin.wrinkles, 0.0F);
    const float oil = face.skin.oil >= 0.0F ? clamp01(face.skin.oil) : 0.5F;
    const float oil_rough_mult = 1.15F - (0.3F * oil);
    const std::uint32_t seed = face.seed != 0U ? face.seed : 0x5A17U;

    const auto find_landmark = [&](std::string_view name) -> std::optional<Vec3> {
        for (const auto& [lname, pos] : canvas.landmarks_mm) {
            if (lname == name) {
                return pos;
            }
        }
        if (const auto mapped = mark_standard_landmark(name)) {
            for (const auto& [lname, pos] : canvas.landmarks_mm) {
                if (lname == *mapped) {
                    return pos;
                }
            }
        }
        return std::nullopt;
    };

    std::vector<PlacedStandardMark> placed_marks;
    for (const FaceMark& mark : face.marks) {
        auto center = find_landmark(mark.at);
        if (!center) {
            continue;
        }
        const auto add_mark = [&](Vec3 c_mm, float angle_sign) {
            PlacedStandardMark pm;
            pm.mark = &mark;
            pm.center_mm = {c_mm.x + (mark.offset.x * 1000.0F * angle_sign),
                            c_mm.y + (mark.offset.y * 1000.0F), c_mm.z};
            pm.radius_mm = mark.size > 0.0F ? (mark.size * 100.0F) : 2.2F;
            pm.half_len_mm = mark.length > 0.0F ? (mark.length * 50.0F) : (pm.radius_mm * 2.5F);
            constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0F;
            const Vec2f cs = slash::cos_sin(mark.angle * kDegToRad * angle_sign);
            pm.cos_a = cs.x;
            pm.sin_a = cs.y;
            if (mark.color.w > 0.0F) {
                pm.color_linear = {static_cast<real_t>(srgb_to_linear_f(to_float(mark.color.x))),
                                   static_cast<real_t>(srgb_to_linear_f(to_float(mark.color.y))),
                                   static_cast<real_t>(srgb_to_linear_f(to_float(mark.color.z)))};
            } else if (mark.kind == "mole") {
                pm.color_linear = {static_cast<real_t>(0.06F), static_cast<real_t>(0.035F),
                                   static_cast<real_t>(0.025F)};
            } else if (mark.kind == "freckles") {
                pm.color_linear = {static_cast<real_t>(0.20F), static_cast<real_t>(0.10F),
                                   static_cast<real_t>(0.055F)};
            } else {
                pm.color_linear = {static_cast<real_t>(0.32F), static_cast<real_t>(0.14F),
                                   static_cast<real_t>(0.12F)};
            }
            placed_marks.push_back(pm);
        };
        add_mark(*center, 1.0F);
        if (mark.mirror) {
            add_mark({-center->x, center->y, center->z}, -1.0F);
        }
    }

    std::vector<float> heights_mm(count, 0.0F);
    const Vec3 empty_base = skin_reflectance(skin_layers(face.tone, kRegCheeks, age));
    const std::array<std::uint8_t, 3> empty_rgb{to_byte(linear_to_srgb_f(to_float(empty_base.x))),
                                                to_byte(linear_to_srgb_f(to_float(empty_base.y))),
                                                to_byte(linear_to_srgb_f(to_float(empty_base.z)))};
    const std::uint8_t empty_rough = to_byte(0.44F * oil_rough_mult);
    const std::uint8_t empty_scatter = to_byte(1.0F / kScatterMaxScale);

    const auto paint_row = [&](std::size_t y) {
        for (std::uint32_t x = 0; x < sz; ++x) {
            const std::size_t idx = (y * sz) + x;
            const std::size_t off = idx * 4U;
            const SkinTexel& tx = canvas.texels[idx];
            if (tx.region == 255U) {
                out.albedo.pixels[off + 0U] = empty_rgb[0];
                out.albedo.pixels[off + 1U] = empty_rgb[1];
                out.albedo.pixels[off + 2U] = empty_rgb[2];
                out.albedo.pixels[off + 3U] = 255U;
                out.roughness.pixels[off + 0U] = empty_rough;
                out.roughness.pixels[off + 1U] = empty_rough;
                out.roughness.pixels[off + 2U] = 0U;
                out.roughness.pixels[off + 3U] = 255U;
                out.cavity.pixels[off + 0U] = 255U;
                out.cavity.pixels[off + 1U] = 255U;
                out.cavity.pixels[off + 2U] = 255U;
                out.cavity.pixels[off + 3U] = 255U;
                out.scatter.pixels[off + 0U] = empty_scatter;
                out.scatter.pixels[off + 1U] = empty_scatter;
                out.scatter.pixels[off + 2U] = empty_scatter;
                out.scatter.pixels[off + 3U] = 255U;
                continue;
            }

            const float px = to_float(tx.position_mm.x);
            const float py = to_float(tx.position_mm.y);
            const float pz = to_float(tx.position_mm.z);

            SkinLayers layers = skin_layers(face.tone, tx.region, age, face.beard, tx.beard);
            const float n_blotch =
                (value_noise_3d(px * 0.045F, py * 0.045F, pz * 0.045F, seed ^ 0x1357U) - 0.5F) *
                2.0F;
            const float n_mottle =
                (value_noise_3d(px * 0.14F, py * 0.14F, pz * 0.14F, seed ^ 0x2468U) - 0.5F) * 2.0F;
            layers.melanin = clamp01(layers.melanin + (0.045F * blotch_strength * n_blotch));
            layers.blood = clamp01(layers.blood + (0.08F * blotch_strength * n_mottle));

            Vec3 col = skin_reflectance(layers);
            if (tx.region == kRegMouth) {
                const Vec3 lip_tint{static_cast<real_t>(srgb_to_linear_f(to_float(face.lips.x))),
                                    static_cast<real_t>(srgb_to_linear_f(to_float(face.lips.y))),
                                    static_cast<real_t>(srgb_to_linear_f(to_float(face.lips.z)))};
                col = {
                    static_cast<real_t>((to_float(col.x) * 0.55F) + (to_float(lip_tint.x) * 0.45F)),
                    static_cast<real_t>((to_float(col.y) * 0.55F) + (to_float(lip_tint.y) * 0.45F)),
                    static_cast<real_t>((to_float(col.z) * 0.55F) +
                                        (to_float(lip_tint.z) * 0.45F))};
            }
            if (tx.region < target_map.size() && target_map[tx.region]) {
                const Vec3& co = target_map[tx.region]->colour_offset;
                col = {static_cast<real_t>(clamp01(to_float(col.x) + to_float(co.x))),
                       static_cast<real_t>(clamp01(to_float(col.y) + to_float(co.y))),
                       static_cast<real_t>(clamp01(to_float(col.z) + to_float(co.z)))};
            }
            if (tx.beard > 0.0F) {
                const float bs = beard_strength(face.beard) * clamp01(tx.beard);
                if (bs > 0.0F) {
                    const float stubble =
                        value_noise_3d(px * 0.9F, py * 0.9F, pz * 0.9F, seed ^ 0x7711U);
                    const float tint = bs * (0.20F + (0.12F * stubble));
                    col = {static_cast<real_t>(to_float(col.x) * (1.0F - (tint * 0.55F))),
                           static_cast<real_t>(to_float(col.y) * (1.0F - (tint * 0.45F))),
                           static_cast<real_t>(to_float(col.z) * (1.0F - (tint * 0.35F)))};
                }
            }

            PoreSpec pore = default_pore_spec(tx.region);
            bool pore_overridden = false;
            if (tx.region < target_map.size() && target_map[tx.region]) {
                if (target_map[tx.region]->pore_mm > 0.0F) {
                    pore.radius_mm = target_map[tx.region]->pore_mm;
                    pore_overridden = true;
                }
                if (target_map[tx.region]->pore_spacing_mm > 0.0F) {
                    pore.spacing_mm = target_map[tx.region]->pore_spacing_mm;
                }
            }
            if (!pore_overridden) {
                pore.radius_mm *= age_pore_mult;
            }

            float pore_depth = 0.0F;
            float line_depth = 0.0F;
            float crease_depth = 0.0F;
            if (tx.region != kRegMouth) {
                if (pore.radius_mm > 0.0F && pore.spacing_mm > 0.0F && pore_strength > 0.0F) {
                    const float sp = pore.spacing_mm;
                    const float inv_sp = 1.0F / sp;
                    const float gx_f = px * inv_sp;
                    const float gy_f = py * inv_sp;
                    const float gz_f = pz * inv_sp;
                    const float inv_r2 = 1.0F / std::max(pore.radius_mm * pore.radius_mm, 1e-6F);
                    const bool wide = (2.2F * pore.radius_mm) > (0.70F * sp);
                    const auto c0x =
                        static_cast<std::int32_t>(std::floor(wide ? gx_f : (gx_f - 0.5F)));
                    const auto c0y =
                        static_cast<std::int32_t>(std::floor(wide ? gy_f : (gy_f - 0.5F)));
                    const auto c0z =
                        static_cast<std::int32_t>(std::floor(wide ? gz_f : (gz_f - 0.5F)));
                    const std::int32_t lo = wide ? -1 : 0;
                    const std::int32_t hi = 1;
                    const std::uint32_t pseed = seed ^ 0xA1B2U;
                    for (std::int32_t dz = lo; dz <= hi; ++dz) {
                        const std::int32_t gz = c0z + dz;
                        for (std::int32_t dy = lo; dy <= hi; ++dy) {
                            const std::int32_t gy = c0y + dy;
                            for (std::int32_t dx = lo; dx <= hi; ++dx) {
                                const std::int32_t gx = c0x + dx;
                                const std::uint32_t h0 = lowbias32(
                                    lowbias32(lowbias32(static_cast<std::uint32_t>(gx) ^ pseed) ^
                                              static_cast<std::uint32_t>(gy)) ^
                                    static_cast<std::uint32_t>(gz));
                                const float jx =
                                    0.25F + (0.50F * (static_cast<float>(h0 & 1023U) / 1023.0F));
                                const float jy =
                                    0.25F +
                                    (0.50F * (static_cast<float>((h0 >> 10U) & 1023U) / 1023.0F));
                                const float jz =
                                    0.25F +
                                    (0.50F * (static_cast<float>((h0 >> 20U) & 1023U) / 1023.0F));
                                const float ddx = px - ((static_cast<float>(gx) + jx) * sp);
                                const float ddy = py - ((static_cast<float>(gy) + jy) * sp);
                                const float ddz = pz - ((static_cast<float>(gz) + jz) * sp);
                                const float d2 = (ddx * ddx) + (ddy * ddy) + (ddz * ddz);
                                const float q2 = d2 * inv_r2;
                                if (q2 < 6.25F) {
                                    const float falloff = slash::exp(-kLn2 * q2) *
                                                          (1.0F - smoothstep_f(4.0F, 6.25F, q2));
                                    pore_depth = std::max(pore_depth, falloff);
                                }
                            }
                        }
                    }
                    pore_depth *= pore_strength;
                }

                const float tlen = std::sqrt((to_float(tx.tension.x) * to_float(tx.tension.x)) +
                                             (to_float(tx.tension.y) * to_float(tx.tension.y)) +
                                             (to_float(tx.tension.z) * to_float(tx.tension.z)));
                float coord = py;
                if (tlen > 1e-5F) {
                    const float inv_t = 1.0F / tlen;
                    const float tx_u = to_float(tx.tension.x) * inv_t;
                    const float tx_v = to_float(tx.tension.y) * inv_t;
                    const float tx_w = to_float(tx.tension.z) * inv_t;
                    coord = (px * tx_u) + (py * tx_v) + (pz * tx_w);
                }
                const float phase = (2.0F * kPi * coord) / 0.8F;
                const float wave = 0.5F - (0.5F * slash::cos_sin(phase).x);
                line_depth = wave * wave * 0.02F * age_line_mult * wrinkle_mult;
                crease_depth = clamp01(tx.crease) * 0.08F * age_line_mult * wrinkle_mult;
            }

            float height_mm = -(pore_depth * 0.08F) - line_depth - crease_depth;
            float rough = default_region_roughness(tx.region);
            if (tx.region < target_map.size() && target_map[tx.region] &&
                target_map[tx.region]->roughness >= 0.0F) {
                rough = target_map[tx.region]->roughness;
            } else {
                rough = std::clamp(rough * oil_rough_mult, 0.12F, 0.92F);
            }

            for (const PlacedStandardMark& pm : placed_marks) {
                const MarkHit mh = eval_standard_mark(pm, tx.position_mm, seed);
                if (mh.cover > 0.0F) {
                    const float c = clamp01(mh.cover);
                    col = {static_cast<real_t>((to_float(col.x) * (1.0F - c)) +
                                               (to_float(mh.color_linear.x) * c)),
                           static_cast<real_t>((to_float(col.y) * (1.0F - c)) +
                                               (to_float(mh.color_linear.y) * c)),
                           static_cast<real_t>((to_float(col.z) * (1.0F - c)) +
                                               (to_float(mh.color_linear.z) * c))};
                    height_mm += mh.height_mm;
                    if (mh.roughness >= 0.0F) {
                        rough = (rough * (1.0F - c)) + (mh.roughness * c);
                    }
                }
            }

            heights_mm[idx] = height_mm;
            const float cav = tx.region == kRegMouth
                                  ? 1.0F
                                  : clamp01(1.0F - (pore_depth * 0.65F) - (line_depth * 8.0F) -
                                            (crease_depth * 3.5F));

            out.albedo.pixels[off + 0U] = to_byte(linear_to_srgb_f(to_float(col.x)));
            out.albedo.pixels[off + 1U] = to_byte(linear_to_srgb_f(to_float(col.y)));
            out.albedo.pixels[off + 2U] = to_byte(linear_to_srgb_f(to_float(col.z)));
            out.albedo.pixels[off + 3U] = 255U;

            const std::uint8_t rb = to_byte(rough);
            out.roughness.pixels[off + 0U] = rb;
            out.roughness.pixels[off + 1U] = rb;
            out.roughness.pixels[off + 2U] = 0U;
            out.roughness.pixels[off + 3U] = 255U;

            const std::uint8_t cb = to_byte(cav);
            out.cavity.pixels[off + 0U] = cb;
            out.cavity.pixels[off + 1U] = cb;
            out.cavity.pixels[off + 2U] = cb;
            out.cavity.pixels[off + 3U] = 255U;

            const std::uint8_t sb = to_byte(default_region_scatter(tx.region) / kScatterMaxScale);
            out.scatter.pixels[off + 0U] = sb;
            out.scatter.pixels[off + 1U] = sb;
            out.scatter.pixels[off + 2U] = sb;
            out.scatter.pixels[off + 3U] = 255U;
        }
    };

    if (pool != nullptr) {
        pool->parallel_for(sz, paint_row);
    } else {
        for (std::size_t y = 0; y < sz; ++y) {
            paint_row(y);
        }
    }

    const auto normal_row = [&](std::size_t y) {
        const std::size_t ym = y > 0U ? (y - 1U) : y;
        const std::size_t yp = (y + 1U) < sz ? (y + 1U) : y;
        for (std::uint32_t x = 0; x < sz; ++x) {
            const std::size_t idx = (y * sz) + x;
            const std::size_t off = idx * 4U;
            if (canvas.texels[idx].region == 255U) {
                out.normal.pixels[off + 0U] = 128U;
                out.normal.pixels[off + 1U] = 128U;
                out.normal.pixels[off + 2U] = 255U;
                out.normal.pixels[off + 3U] = 255U;
                continue;
            }
            const std::size_t xm = x > 0U ? (x - 1U) : x;
            const std::size_t xp = (x + 1U) < sz ? (x + 1U) : x;
            const std::size_t il = (y * sz) + xm;
            const std::size_t ir = (y * sz) + xp;
            const std::size_t iu = (ym * sz) + x;
            const std::size_t id = (yp * sz) + x;
            const float hl = canvas.texels[il].region != 255U ? heights_mm[il] : heights_mm[idx];
            const float hr = canvas.texels[ir].region != 255U ? heights_mm[ir] : heights_mm[idx];
            const float hu = canvas.texels[iu].region != 255U ? heights_mm[iu] : heights_mm[idx];
            const float hd = canvas.texels[id].region != 255U ? heights_mm[id] : heights_mm[idx];

            const auto span_mm = [&](std::size_t a, std::size_t b) {
                if (canvas.texels[a].region == 255U || canvas.texels[b].region == 255U) {
                    return 0.4F;
                }
                const Vec3 d = canvas.texels[b].position_mm - canvas.texels[a].position_mm;
                const float len =
                    std::sqrt((to_float(d.x) * to_float(d.x)) + (to_float(d.y) * to_float(d.y)) +
                              (to_float(d.z) * to_float(d.z)));
                return std::max(len, 0.05F);
            };
            const float dhdx = (hr - hl) / span_mm(il, ir);
            const float dhdy = (hd - hu) / span_mm(iu, id);
            const float nx = -dhdx;
            const float ny = -dhdy;
            const float nz = 1.0F;
            const float inv = 1.0F / std::sqrt((nx * nx) + (ny * ny) + (nz * nz));
            out.normal.pixels[off + 0U] = to_byte(0.5F + (0.5F * nx * inv));
            out.normal.pixels[off + 1U] = to_byte(0.5F + (0.5F * ny * inv));
            out.normal.pixels[off + 2U] = to_byte(0.5F + (0.5F * nz * inv));
            out.normal.pixels[off + 3U] = 255U;
        }
    };

    if (pool != nullptr) {
        pool->parallel_for(sz, normal_row);
    } else {
        for (std::size_t y = 0; y < sz; ++y) {
            normal_row(y);
        }
    }

    return out;
}

}
