#include "slash/scene3d/face_sliders.hpp"

#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
#include "slash/world/face.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::scene3d {
namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kFalloffMeters = 0.015;
constexpr double kCentralDiffSigma = 1e-3;

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

Vec3d to_d(Vec3 v) {
    return {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z)};
}

Vec3d operator+(Vec3d a, Vec3d b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3d operator-(Vec3d a, Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3d operator*(Vec3d a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}

double dot_d(Vec3d a, Vec3d b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Vec3d cross_d(Vec3d a, Vec3d b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

double len_d(Vec3d a) {
    return std::sqrt(dot_d(a, a));
}

Vec3d round_f32(Vec3d a) {
    return {static_cast<double>(static_cast<float>(a.x)),
            static_cast<double>(static_cast<float>(a.y)),
            static_cast<double>(static_cast<float>(a.z))};
}

std::uint32_t lm_idx(std::string_view name) {
    const auto& names = world::standard_landmark_names();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == name) {
            return static_cast<std::uint32_t>(i);
        }
    }
    return 0U;
}

FaceMeasure make_dist(std::string_view a, std::string_view b) {
    FaceMeasure m;
    m.kind = FaceMeasure::Kind::Distance;
    m.landmarks = {lm_idx(a), lm_idx(b), 0U};
    m.axis = {0.0F, 0.0F, 1.0F};
    return m;
}

FaceMeasure make_proj(std::string_view a, Vec3 axis) {
    FaceMeasure m;
    m.kind = FaceMeasure::Kind::Projection;
    const std::uint32_t ia = lm_idx(a);
    m.landmarks = {ia, ia, ia};
    m.axis = axis;
    return m;
}

FaceMeasure make_angle_3(std::string_view vertex, std::string_view a, std::string_view b) {
    FaceMeasure m;
    m.kind = FaceMeasure::Kind::Angle;
    m.landmarks = {lm_idx(vertex), lm_idx(a), lm_idx(b)};
    m.axis = {0.0F, 1.0F, 0.0F};
    return m;
}

FaceMeasure make_angle_2(std::string_view a, std::string_view b, Vec3 up_axis) {
    FaceMeasure m;
    m.kind = FaceMeasure::Kind::Angle;
    const std::uint32_t ia = lm_idx(a);
    m.landmarks = {ia, lm_idx(b), ia};
    m.axis = up_axis;
    return m;
}

FaceMeasure measure_for_slider(std::string_view name) {
    const Vec3 kPosX{1.0F, 0.0F, 0.0F};
    const Vec3 kNegX{-1.0F, 0.0F, 0.0F};
    const Vec3 kPosY{0.0F, 1.0F, 0.0F};
    const Vec3 kNegY{0.0F, -1.0F, 0.0F};
    const Vec3 kPosZ{0.0F, 0.0F, 1.0F};
    const Vec3 kNegZ{0.0F, 0.0F, -1.0F};

    if (name == "forehead_height") {
        return make_dist("nose_bridge_0", "vertex");
    }
    if (name == "forehead_slope") {
        return make_angle_2("nose_bridge_0", "vertex", kNegZ);
    }
    if (name == "forehead_width") {
        return make_dist("brow_l_4", "brow_r_4");
    }
    if (name == "forehead_curve") {
        return make_proj("vertex", kPosZ);
    }

    if (name == "brow_ridge_projection") {
        return make_proj("brow_l_0", kPosZ);
    }
    if (name == "brow_ridge_height_l") {
        return make_proj("brow_l_2", kPosY);
    }
    if (name == "brow_ridge_height_r") {
        return make_proj("brow_r_2", kPosY);
    }
    if (name == "glabella_projection") {
        return make_proj("nose_bridge_0", kPosZ);
    }
    if (name == "brow_ridge_width") {
        return make_dist("brow_l_3", "brow_r_3");
    }

    if (name == "temple_hollow_l") {
        return make_proj("brow_l_4", kNegX);
    }
    if (name == "temple_hollow_r") {
        return make_proj("brow_r_4", kPosX);
    }
    if (name == "temple_width_l") {
        return make_proj("jaw_16", kPosX);
    }
    if (name == "temple_width_r") {
        return make_proj("jaw_00", kNegX);
    }

    if (name == "eye_spacing") {
        return make_dist("eye_l_0", "eye_r_0");
    }
    if (name == "eye_height_l") {
        return make_proj("eye_l_1", kPosY);
    }
    if (name == "eye_height_r") {
        return make_proj("eye_r_1", kPosY);
    }
    if (name == "eye_depth_l") {
        return make_proj("eye_l_0", kNegZ);
    }
    if (name == "eye_depth_r") {
        return make_proj("eye_r_0", kNegZ);
    }
    if (name == "eye_width_l") {
        return make_dist("eye_l_0", "eye_l_3");
    }
    if (name == "eye_width_r") {
        return make_dist("eye_r_0", "eye_r_3");
    }
    if (name == "eye_opening_l") {
        return make_dist("eye_l_1", "eye_l_5");
    }
    if (name == "eye_opening_r") {
        return make_dist("eye_r_1", "eye_r_5");
    }
    if (name == "canthal_tilt_l") {
        return make_angle_2("eye_l_0", "eye_l_3", kPosY);
    }
    if (name == "canthal_tilt_r") {
        return make_angle_2("eye_r_0", "eye_r_3", kPosY);
    }
    if (name == "lid_fold_l") {
        return make_proj("eye_l_2", kPosZ);
    }
    if (name == "lid_fold_r") {
        return make_proj("eye_r_2", kPosZ);
    }
    if (name == "lid_hood_l") {
        return make_dist("brow_l_2", "eye_l_2");
    }
    if (name == "lid_hood_r") {
        return make_dist("brow_r_2", "eye_r_2");
    }
    if (name == "lid_crease_height_l") {
        return make_proj("eye_l_2", kPosY);
    }
    if (name == "lid_crease_height_r") {
        return make_proj("eye_r_2", kPosY);
    }
    if (name == "lower_lid_fullness_l") {
        return make_proj("eye_l_4", kPosZ);
    }
    if (name == "lower_lid_fullness_r") {
        return make_proj("eye_r_4", kPosZ);
    }
    if (name == "inner_corner_height_l") {
        return make_proj("eye_l_0", kPosY);
    }
    if (name == "inner_corner_height_r") {
        return make_proj("eye_r_0", kPosY);
    }
    if (name == "tear_trough_depth_l") {
        return make_proj("eye_l_5", kNegZ);
    }
    if (name == "tear_trough_depth_r") {
        return make_proj("eye_r_5", kNegZ);
    }

    if (name == "nose_bridge_height") {
        return make_proj("nose_bridge_1", kPosZ);
    }
    if (name == "nose_bridge_width") {
        return make_dist("eye_l_0", "eye_r_0");
    }
    if (name == "nasion_height") {
        return make_proj("nose_bridge_0", kPosY);
    }
    if (name == "nose_root_width") {
        return make_dist("brow_l_0", "brow_r_0");
    }
    if (name == "dorsum_hump") {
        return make_proj("nose_bridge_2", kPosZ);
    }
    if (name == "dorsum_width") {
        return make_dist("eye_l_5", "eye_r_5");
    }
    if (name == "nose_length") {
        return make_dist("nose_bridge_0", "nose_base_2");
    }
    if (name == "tip_projection") {
        return make_proj("nose_base_2", kPosZ);
    }
    if (name == "tip_rotation") {
        return make_angle_2("nose_bridge_2", "nose_base_2", kPosY);
    }
    if (name == "tip_width") {
        return make_dist("nose_base_1", "nose_base_3");
    }
    if (name == "tip_bulb") {
        return make_proj("nose_bridge_3", kPosY);
    }
    if (name == "supratip_break") {
        return make_proj("nose_bridge_2", kNegY);
    }
    if (name == "infratip_lobule") {
        return make_proj("nose_base_2", kNegY);
    }
    if (name == "columella_show") {
        return make_dist("nose_bridge_3", "lip_outer_3");
    }
    if (name == "nostril_width") {
        return make_dist("nose_base_0", "nose_base_4");
    }
    if (name == "alar_crease_depth") {
        return make_proj("nose_base_1", kNegZ);
    }
    if (name == "nose_deviation") {
        return make_proj("nose_base_2", kPosX);
    }
    if (name == "nostril_flare_l") {
        return make_proj("nose_base_4", kPosX);
    }
    if (name == "nostril_flare_r") {
        return make_proj("nose_base_0", kNegX);
    }
    if (name == "nostril_size_l") {
        return make_dist("nose_base_3", "nose_base_4");
    }
    if (name == "nostril_size_r") {
        return make_dist("nose_base_0", "nose_base_1");
    }

    if (name == "cheekbone_height_l") {
        return make_proj("jaw_15", kPosY);
    }
    if (name == "cheekbone_height_r") {
        return make_proj("jaw_01", kPosY);
    }
    if (name == "cheekbone_width_l") {
        return make_proj("jaw_15", kPosX);
    }
    if (name == "cheekbone_width_r") {
        return make_proj("jaw_01", kNegX);
    }
    if (name == "cheekbone_projection_l") {
        return make_proj("jaw_15", kPosZ);
    }
    if (name == "cheekbone_projection_r") {
        return make_proj("jaw_01", kPosZ);
    }
    if (name == "cheek_hollow_l") {
        return make_proj("jaw_14", kNegX);
    }
    if (name == "cheek_hollow_r") {
        return make_proj("jaw_02", kPosX);
    }
    if (name == "cheek_fullness_l") {
        return make_proj("jaw_14", kPosZ);
    }
    if (name == "cheek_fullness_r") {
        return make_proj("jaw_02", kPosZ);
    }
    if (name == "malar_fat_l") {
        return make_proj("eye_l_4", kPosY);
    }
    if (name == "malar_fat_r") {
        return make_proj("eye_r_4", kPosY);
    }
    if (name == "nasolabial_depth_l") {
        return make_proj("nose_base_4", kNegZ);
    }
    if (name == "nasolabial_depth_r") {
        return make_proj("nose_base_0", kNegZ);
    }
    if (name == "nostril_angle_l") {
        return make_angle_2("nose_base_2", "nose_base_4", kPosY);
    }
    if (name == "nostril_angle_r") {
        return make_angle_2("nose_base_2", "nose_base_0", kPosY);
    }

    if (name == "mouth_width") {
        return make_dist("lip_outer_0", "lip_outer_6");
    }
    if (name == "mouth_height") {
        return make_proj("lip_inner_2", kPosY);
    }
    if (name == "mouth_protrusion") {
        return make_proj("lip_outer_3", kPosZ);
    }
    if (name == "upper_lip_fullness") {
        return make_dist("lip_outer_3", "lip_inner_2");
    }
    if (name == "lower_lip_fullness") {
        return make_dist("lip_inner_6", "lip_outer_9");
    }
    if (name == "upper_lip_projection") {
        return make_proj("lip_outer_2", kPosZ);
    }
    if (name == "lower_lip_projection") {
        return make_proj("lip_outer_9", kPosZ);
    }
    if (name == "cupids_bow_height") {
        return make_proj("lip_outer_3", kPosY);
    }
    if (name == "cupids_bow_width") {
        return make_dist("lip_outer_2", "lip_outer_4");
    }
    if (name == "lip_tubercle") {
        return make_proj("lip_inner_2", kPosZ);
    }
    if (name == "philtrum_depth") {
        return make_proj("lip_outer_4", kNegZ);
    }
    if (name == "philtrum_width") {
        return make_dist("nose_base_1", "nose_base_3");
    }
    if (name == "philtrum_length") {
        return make_dist("nose_base_2", "lip_outer_3");
    }
    if (name == "mentolabial_depth") {
        return make_proj("lip_outer_8", kNegZ);
    }
    if (name == "mouth_corner_tilt_l") {
        return make_angle_2("lip_inner_4", "lip_outer_6", kPosY);
    }
    if (name == "mouth_corner_tilt_r") {
        return make_angle_2("lip_inner_0", "lip_outer_0", kPosY);
    }
    if (name == "mouth_corner_depth_l") {
        return make_proj("lip_outer_6", kNegZ);
    }
    if (name == "mouth_corner_depth_r") {
        return make_proj("lip_outer_0", kNegZ);
    }
    if (name == "marionette_depth_l") {
        return make_proj("lip_outer_7", kNegZ);
    }
    if (name == "marionette_depth_r") {
        return make_proj("lip_outer_11", kNegZ);
    }

    if (name == "jaw_width") {
        return make_dist("jaw_04", "jaw_12");
    }
    if (name == "jaw_length") {
        return make_dist("tragus_l", "jaw_12");
    }
    if (name == "chin_projection") {
        return make_proj("jaw_08", kPosZ);
    }
    if (name == "chin_width") {
        return make_dist("jaw_07", "jaw_09");
    }
    if (name == "chin_height") {
        return make_dist("lip_outer_9", "jaw_08");
    }
    if (name == "chin_cleft") {
        return make_dist("jaw_07", "jaw_08");
    }
    if (name == "chin_squareness") {
        return make_dist("jaw_06", "jaw_10");
    }
    if (name == "chin_offset") {
        return make_proj("jaw_08", kPosX);
    }
    if (name == "submental_fullness") {
        return make_proj("jaw_08", kNegY);
    }
    if (name == "jaw_angle_l") {
        return make_angle_3("jaw_12", "jaw_16", "jaw_08");
    }
    if (name == "jaw_angle_r") {
        return make_angle_3("jaw_04", "jaw_00", "jaw_08");
    }
    if (name == "jaw_angle_height_l") {
        return make_proj("jaw_12", kPosY);
    }
    if (name == "jaw_angle_height_r") {
        return make_proj("jaw_04", kPosY);
    }
    if (name == "jaw_flare_l") {
        return make_proj("jaw_12", kPosX);
    }
    if (name == "jaw_flare_r") {
        return make_proj("jaw_04", kNegX);
    }
    if (name == "jowl_l") {
        return make_proj("jaw_11", kNegY);
    }
    if (name == "jowl_r") {
        return make_proj("jaw_05", kNegY);
    }

    if (name == "ear_size_l") {
        return make_dist("helix_top_l", "lobe_l");
    }
    if (name == "ear_size_r") {
        return make_dist("helix_top_r", "lobe_r");
    }
    if (name == "ear_angle_l") {
        return make_angle_2("tragus_l", "helix_top_l", kPosX);
    }
    if (name == "ear_angle_r") {
        return make_angle_2("tragus_r", "helix_top_r", kNegX);
    }
    if (name == "ear_rotation_l") {
        return make_angle_2("lobe_l", "helix_top_l", kNegZ);
    }
    if (name == "ear_rotation_r") {
        return make_angle_2("lobe_r", "helix_top_r", kNegZ);
    }
    if (name == "ear_height_l") {
        return make_proj("tragus_l", kPosY);
    }
    if (name == "ear_height_r") {
        return make_proj("tragus_r", kPosY);
    }
    if (name == "ear_width_l") {
        return make_dist("tragus_l", "helix_top_l");
    }
    if (name == "ear_width_r") {
        return make_dist("tragus_r", "helix_top_r");
    }
    if (name == "lobe_size_l") {
        return make_dist("tragus_l", "lobe_l");
    }
    if (name == "lobe_size_r") {
        return make_dist("tragus_r", "lobe_r");
    }
    if (name == "lobe_attachment_l") {
        return make_proj("lobe_l", kPosZ);
    }
    if (name == "lobe_attachment_r") {
        return make_proj("lobe_r", kPosZ);
    }
    if (name == "helix_roll_l") {
        return make_proj("helix_top_l", kPosX);
    }
    if (name == "helix_roll_r") {
        return make_proj("helix_top_r", kNegX);
    }
    if (name == "tragus_size_l") {
        return make_proj("tragus_l", kPosX);
    }
    if (name == "tragus_size_r") {
        return make_proj("tragus_r", kNegX);
    }
    if (name == "antihelix_fold_l") {
        return make_proj("helix_top_l", kNegZ);
    }
    if (name == "antihelix_fold_r") {
        return make_proj("helix_top_r", kNegZ);
    }
    if (name == "concha_depth_l") {
        return make_proj("tragus_l", kNegX);
    }
    if (name == "concha_depth_r") {
        return make_proj("tragus_r", kPosX);
    }

    if (name == "neck_width") {
        return make_dist("jaw_03", "jaw_13");
    }
    if (name == "neck_depth") {
        return make_dist("jaw_08", "inion");
    }
    if (name == "neck_length") {
        return make_proj("inion", kNegY);
    }
    if (name == "adams_apple") {
        return make_proj("jaw_08", kPosZ);
    }
    if (name == "neck_slope") {
        return make_angle_2("inion", "jaw_08", kPosY);
    }
    if (name == "neck_taper") {
        return make_dist("jaw_05", "jaw_11");
    }

    if (name == "head_width") {
        return make_dist("tragus_l", "tragus_r");
    }
    if (name == "head_length") {
        return make_dist("nose_bridge_0", "inion");
    }
    if (name == "head_height") {
        return make_dist("jaw_08", "vertex");
    }
    if (name == "crown_height") {
        return make_proj("vertex", kPosY);
    }
    if (name == "occiput_projection") {
        return make_proj("inion", kNegZ);
    }
    if (name == "face_height") {
        return make_dist("brow_l_2", "jaw_08");
    }
    if (name == "face_width") {
        return make_dist("jaw_01", "jaw_15");
    }
    if (name == "midface_length") {
        return make_dist("eye_l_0", "lip_outer_3");
    }
    return make_dist("nose_base_2", "jaw_08");
}

struct MaskKey {
    std::uint32_t region_bits = 0;
    int side = 0;
    auto operator<=>(const MaskKey&) const = default;
};

MaskKey mask_key_for_slider(const world::FaceSliderDef& def) {
    MaskKey key;
    if (def.name.ends_with("_l")) {
        key.side = 1;
    } else if (def.name.ends_with("_r")) {
        key.side = -1;
    }
    const auto bit = [](FaceRegion r) -> std::uint32_t {
        return 1U << static_cast<std::uint32_t>(r);
    };
    if (def.family == "forehead") {
        key.region_bits = bit(FaceRegion::Forehead) | bit(FaceRegion::Scalp);
    } else if (def.family == "brow_ridge") {
        key.region_bits = bit(FaceRegion::BrowRidge);
    } else if (def.family == "temples") {
        key.region_bits = bit(FaceRegion::Temples);
    } else if (def.family == "eyes") {
        key.region_bits = bit(FaceRegion::Eyes);
    } else if (def.family == "nose") {
        key.region_bits = bit(FaceRegion::Nose);
    } else if (def.family == "cheeks") {
        key.region_bits = bit(FaceRegion::Cheeks);
    } else if (def.family == "mouth") {
        key.region_bits = bit(FaceRegion::Mouth);
    } else if (def.family == "jaw") {
        if (def.name.starts_with("chin_") || def.name == "submental_fullness") {
            key.region_bits = bit(FaceRegion::Chin) | bit(FaceRegion::Jaw);
        } else {
            key.region_bits = bit(FaceRegion::Jaw) | bit(FaceRegion::Chin);
        }
    } else if (def.family == "ears") {
        key.region_bits = bit(FaceRegion::Ears);
    } else if (def.family == "neck") {
        key.region_bits = bit(FaceRegion::Neck);
    } else {
        key.region_bits = ~0U;
    }
    return key;
}

struct RegionMask {
    std::vector<std::uint32_t> vertices;
    std::vector<float> falloff;
    std::vector<float> dense;
};

RegionMask build_region_mask(const FaceBase& base, std::span<const Vec3> rest, MaskKey key) {
    RegionMask mask;
    const std::size_t skin_count = base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()
                                       ? 0
                                       : base.rest.meshes[0].surfaces[0].vertices.size();
    mask.dense.assign(rest.size(), 0.0F);
    if (skin_count == 0) {
        return mask;
    }

    if (key.region_bits == ~0U && key.side == 0) {
        mask.vertices.reserve(skin_count);
        mask.falloff.reserve(skin_count);
        for (std::size_t v = 0; v < skin_count; ++v) {
            mask.vertices.push_back(static_cast<std::uint32_t>(v));
            mask.falloff.push_back(1.0F);
            mask.dense[v] = 1.0F;
        }
        return mask;
    }

    std::vector<std::uint32_t> inside;
    std::vector<std::uint8_t> is_inside(skin_count, 0);
    Vec3d bmin{1e9, 1e9, 1e9};
    Vec3d bmax{-1e9, -1e9, -1e9};
    for (std::size_t v = 0; v < skin_count && v < base.regions.size(); ++v) {
        const std::uint32_t rbit = 1U << static_cast<std::uint32_t>(base.regions[v]);
        if ((key.region_bits & rbit) == 0U) {
            continue;
        }
        const auto px = static_cast<double>(rest[v].x);
        if (key.side > 0 && px < -0.004) {
            continue;
        }
        if (key.side < 0 && px > 0.004) {
            continue;
        }
        is_inside[v] = 1;
        inside.push_back(static_cast<std::uint32_t>(v));
        const Vec3d p = to_d(rest[v]);
        bmin.x = std::min(bmin.x, p.x);
        bmin.y = std::min(bmin.y, p.y);
        bmin.z = std::min(bmin.z, p.z);
        bmax.x = std::max(bmax.x, p.x);
        bmax.y = std::max(bmax.y, p.y);
        bmax.z = std::max(bmax.z, p.z);
    }
    if (inside.empty()) {
        return mask;
    }

    struct Cell {
        std::int32_t x = 0;
        std::int32_t y = 0;
        std::int32_t z = 0;
        auto operator<=>(const Cell&) const = default;
    };
    const auto cell_of = [](Vec3d p) -> Cell {
        return {static_cast<std::int32_t>(std::floor(p.x / kFalloffMeters)),
                static_cast<std::int32_t>(std::floor(p.y / kFalloffMeters)),
                static_cast<std::int32_t>(std::floor(p.z / kFalloffMeters))};
    };
    std::map<Cell, std::vector<std::uint32_t>> grid;
    for (const std::uint32_t v : inside) {
        grid[cell_of(to_d(rest[v]))].push_back(v);
    }

    const double pad = kFalloffMeters + 1e-6;
    const double max_d2 = kFalloffMeters * kFalloffMeters;
    for (std::size_t v = 0; v < skin_count; ++v) {
        if (is_inside[v] != 0) {
            mask.vertices.push_back(static_cast<std::uint32_t>(v));
            mask.falloff.push_back(1.0F);
            mask.dense[v] = 1.0F;
            continue;
        }
        const Vec3d p = to_d(rest[v]);
        if (p.x < bmin.x - pad || p.x > bmax.x + pad || p.y < bmin.y - pad || p.y > bmax.y + pad ||
            p.z < bmin.z - pad || p.z > bmax.z + pad) {
            continue;
        }
        const Cell c = cell_of(p);
        double best_d2 = max_d2;
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
            for (std::int32_t dy = -1; dy <= 1; ++dy) {
                for (std::int32_t dz = -1; dz <= 1; ++dz) {
                    const auto it = grid.find({c.x + dx, c.y + dy, c.z + dz});
                    if (it == grid.end()) {
                        continue;
                    }
                    for (const std::uint32_t iv : it->second) {
                        const Vec3d diff = p - to_d(rest[iv]);
                        const double d2 = dot_d(diff, diff);
                        if (d2 < best_d2) {
                            best_d2 = d2;
                        }
                    }
                }
            }
        }
        if (best_d2 < max_d2) {
            const double d = std::sqrt(best_d2);
            const Vec2f cs = slash::cos_sin(static_cast<float>((kPi * d) / kFalloffMeters));
            const auto w = static_cast<float>(0.5 * (1.0 + static_cast<double>(cs.x)));
            if (w > 1e-6F) {
                mask.vertices.push_back(static_cast<std::uint32_t>(v));
                mask.falloff.push_back(w);
                mask.dense[v] = w;
            }
        }
    }
    return mask;
}

RegionMask build_slider_mask(const FaceBase& base, std::span<const Vec3> rest,
                             const RegionMask& family_mask, const FaceMeasure& measure, int side,
                             bool localize_to_landmarks) {
    if (family_mask.vertices.empty()) {
        return family_mask;
    }
    std::vector<Vec3d> anchors;
    std::vector<std::uint32_t> anchor_verts;
    const auto add_lm = [&](std::uint32_t lid) {
        if (lid < base.landmarks.size() && base.landmarks[lid] < rest.size()) {
            const std::uint32_t v = base.landmarks[lid];
            anchor_verts.push_back(v);
            anchors.push_back(to_d(rest[v]));
        }
    };
    add_lm(measure.landmarks[0]);
    if (measure.kind != FaceMeasure::Kind::Projection) {
        add_lm(measure.landmarks[1]);
    }
    if (measure.kind == FaceMeasure::Kind::Angle && measure.landmarks[2] != measure.landmarks[0] &&
        measure.landmarks[2] != measure.landmarks[1]) {
        add_lm(measure.landmarks[2]);
    }
    if (anchors.empty()) {
        return family_mask;
    }
    const std::size_t skin_count = base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()
                                       ? 0
                                       : base.rest.meshes[0].surfaces[0].vertices.size();
    if (!localize_to_landmarks) {
        bool all_supported = true;
        for (const std::uint32_t av : anchor_verts) {
            if (av >= family_mask.dense.size() || family_mask.dense[av] < 0.99F) {
                all_supported = false;
                break;
            }
        }
        if (all_supported) {
            return family_mask;
        }
        RegionMask out;
        out.dense = family_mask.dense;
        for (std::size_t v = 0; v < skin_count; ++v) {
            const Vec3d p = to_d(rest[v]);
            if (side > 0 && p.x < -0.004) {
                continue;
            }
            if (side < 0 && p.x > 0.004) {
                continue;
            }
            double best_d = std::numeric_limits<double>::infinity();
            for (const Vec3d& a : anchors) {
                best_d = std::min(best_d, len_d(p - a));
            }
            if (best_d >= kFalloffMeters) {
                continue;
            }
            const double t = best_d / kFalloffMeters;
            const Vec2f cs = slash::cos_sin(static_cast<float>(kPi * t));
            const auto local_w = static_cast<float>(0.5 * (1.0 + static_cast<double>(cs.x)));
            if (local_w > out.dense[v]) {
                out.dense[v] = local_w;
            }
        }
        for (std::size_t v = 0; v < skin_count; ++v) {
            if (out.dense[v] > 1e-6F) {
                out.vertices.push_back(static_cast<std::uint32_t>(v));
                out.falloff.push_back(out.dense[v]);
            }
        }
        return out;
    }
    constexpr double kCoreRadius = 0.0;
    const double max_r = kCoreRadius + kFalloffMeters;
    RegionMask out;
    out.dense.assign(rest.size(), 0.0F);
    for (std::size_t v = 0; v < skin_count; ++v) {
        const Vec3d p = to_d(rest[v]);
        double best_d = std::numeric_limits<double>::infinity();
        for (const Vec3d& a : anchors) {
            best_d = std::min(best_d, len_d(p - a));
        }
        if (best_d >= max_r) {
            continue;
        }
        double local_w = 1.0;
        if (best_d > kCoreRadius) {
            const double t = (best_d - kCoreRadius) / kFalloffMeters;
            const Vec2f cs = slash::cos_sin(static_cast<float>(kPi * t));
            local_w = 0.5 * (1.0 + static_cast<double>(cs.x));
        }
        const auto w = static_cast<float>(local_w);
        if (w > 1e-6F) {
            out.vertices.push_back(static_cast<std::uint32_t>(v));
            out.falloff.push_back(w);
            out.dense[v] = w;
        }
    }
    return out;
}

double eval_measure_points(const FaceMeasure& measure, Vec3d p0, Vec3d p1, Vec3d p2, Vec3d rest0) {
    if (measure.kind == FaceMeasure::Kind::Distance) {
        return len_d(p1 - p0) * 1000.0;
    }
    if (measure.kind == FaceMeasure::Kind::Projection) {
        const Vec3d axis = to_d(measure.axis);
        return dot_d(p0 - rest0, axis) * 1000.0;
    }
    if (measure.landmarks[2] != measure.landmarks[0] &&
        measure.landmarks[2] != measure.landmarks[1]) {
        const Vec3d u = p1 - p0;
        const Vec3d v = p2 - p0;
        const double sin_part = len_d(cross_d(u, v));
        const double cos_part = dot_d(u, v);
        return static_cast<double>(
                   slash::atan2(static_cast<float>(sin_part), static_cast<float>(cos_part))) *
               kRadToDeg;
    }
    const Vec3d v = p1 - p0;
    const Vec3d up = to_d(measure.axis);
    const double up_comp = dot_d(v, up);
    const Vec3d flat = v - (up * up_comp);
    const double flat_len = len_d(flat);
    return static_cast<double>(
               slash::atan2(static_cast<float>(up_comp), static_cast<float>(flat_len))) *
           kRadToDeg;
}

Vec3d mode_delta_at(const FaceMode& mode, std::uint32_t vertex) {
    const auto it = std::ranges::lower_bound(mode.vertices, vertex);
    if (it == mode.vertices.end() || *it != vertex) {
        return {};
    }
    const auto idx = static_cast<std::size_t>(it - mode.vertices.begin());
    if (idx >= mode.offsets.size()) {
        return {};
    }
    return to_d(mode.offsets[idx]);
}

}

std::vector<Vec3> base_rest_positions(const FaceBase& base) {
    std::vector<Vec3> out;
    if (base.rest.meshes.empty()) {
        return out;
    }
    out.reserve(base.vertex_count());
    for (const ModelSurface& surf : base.rest.meshes[0].surfaces) {
        for (const render::Vertex3D& v : surf.vertices) {
            out.push_back({static_cast<real_t>(v.position[0]), static_cast<real_t>(v.position[1]),
                           static_cast<real_t>(v.position[2])});
        }
    }
    return out;
}

double evaluate_face_measure(const FaceBase& base, const FaceMeasure& measure,
                             std::span<const Vec3> positions) {
    const auto rest_pos_at = [&](std::uint32_t lm_id) -> Vec3d {
        if (lm_id >= base.landmarks.size()) {
            return {};
        }
        const std::uint32_t v = base.landmarks[lm_id];
        if (base.rest.meshes.empty()) {
            return {};
        }
        std::size_t offset = 0;
        for (const ModelSurface& surf : base.rest.meshes[0].surfaces) {
            if (v >= offset && v < offset + surf.vertices.size()) {
                const auto& p = surf.vertices[v - offset].position;
                return {static_cast<double>(p[0]), static_cast<double>(p[1]),
                        static_cast<double>(p[2])};
            }
            offset += surf.vertices.size();
        }
        return {};
    };
    const auto cur_pos_at = [&](std::uint32_t lm_id) -> Vec3d {
        if (lm_id >= base.landmarks.size()) {
            return {};
        }
        const std::uint32_t v = base.landmarks[lm_id];
        return v < positions.size() ? to_d(positions[v]) : Vec3d{};
    };
    return eval_measure_points(measure, cur_pos_at(measure.landmarks[0]),
                               cur_pos_at(measure.landmarks[1]), cur_pos_at(measure.landmarks[2]),
                               rest_pos_at(measure.landmarks[0]));
}

std::vector<double> measure_face(const FaceBase& base, std::span<const Vec3> positions) {
    const auto& defs = world::face_sliders();
    std::vector<double> out(defs.size(), 0.0);
    for (std::size_t i = 0; i < defs.size(); ++i) {
        const FaceMeasure m = i < base.region_sliders.size() ? base.region_sliders[i].measure
                                                             : measure_for_slider(defs[i].name);
        out[i] = evaluate_face_measure(base, m, positions);
    }
    return out;
}

std::vector<RegionSlider> build_region_sliders(const FaceBase& base, jobs::Pool* pool) {
    const auto& defs = world::face_sliders();
    const std::size_t n_sliders = defs.size();
    const std::size_t n_modes = base.identity.size();
    const std::vector<Vec3> rest = base_rest_positions(base);

    std::vector<RegionSlider> out(n_sliders);
    std::vector<FaceMeasure> measures(n_sliders);
    std::vector<MaskKey> keys(n_sliders);
    std::map<MaskKey, RegionMask> masks;
    std::unordered_map<std::string_view, std::vector<std::size_t>> families;

    for (std::size_t i = 0; i < n_sliders; ++i) {
        out[i].name = std::string(defs[i].name);
        out[i].family = std::string(defs[i].family);
        measures[i] = measure_for_slider(defs[i].name);
        out[i].measure = measures[i];
        keys[i] = mask_key_for_slider(defs[i]);
        if (!masks.contains(keys[i])) {
            masks.emplace(keys[i], build_region_mask(base, rest, keys[i]));
        }
        families[defs[i].family].push_back(i);
    }

    const std::size_t n_lm = base.landmarks.size();
    std::vector<Vec3d> lm_rest(n_lm);
    for (std::size_t l = 0; l < n_lm; ++l) {
        const std::uint32_t v = base.landmarks[l];
        lm_rest[l] = v < rest.size() ? to_d(rest[v]) : Vec3d{};
    }

    std::vector<std::vector<Vec3d>> lm_mode_delta(n_modes, std::vector<Vec3d>(n_lm));
    for (std::size_t m = 0; m < n_modes; ++m) {
        for (std::size_t l = 0; l < n_lm; ++l) {
            lm_mode_delta[m][l] = mode_delta_at(base.identity[m], base.landmarks[l]);
        }
    }

    const std::size_t skin_vcount = base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()
                                        ? 0
                                        : base.rest.meshes[0].surfaces[0].vertices.size();
    std::vector<std::array<std::uint32_t, 3>> skin_tris;
    std::vector<Vec3d> skin_rest_normals;
    std::vector<std::vector<std::size_t>> skin_v_tris(skin_vcount);
    if (skin_vcount > 0) {
        const auto& idx_arr = base.rest.meshes[0].surfaces[0].indices;
        skin_tris.reserve(idx_arr.size() / 3);
        skin_rest_normals.reserve(idx_arr.size() / 3);
        for (std::size_t i = 0; i + 2 < idx_arr.size(); i += 3) {
            const std::uint32_t a = idx_arr[i + 0];
            const std::uint32_t b = idx_arr[i + 1];
            const std::uint32_t c = idx_arr[i + 2];
            if (a >= skin_vcount || b >= skin_vcount || c >= skin_vcount) {
                continue;
            }
            const Vec3d rest_n =
                cross_d(to_d(rest[b]) - to_d(rest[a]), to_d(rest[c]) - to_d(rest[a]));
            if (dot_d(rest_n, rest_n) <= 1e-18) {
                continue;
            }
            const std::size_t ti = skin_tris.size();
            skin_tris.push_back({a, b, c});
            skin_rest_normals.push_back(rest_n);
            skin_v_tris[a].push_back(ti);
            skin_v_tris[b].push_back(ti);
            skin_v_tris[c].push_back(ti);
        }
    }

    const auto compute_row = [&](const FaceMeasure& meas, const RegionMask& mask) {
        std::vector<double> grad(n_modes, 0.0);
        if (n_modes == 0 || mask.vertices.empty()) {
            return grad;
        }
        const std::uint32_t l0 = meas.landmarks[0];
        const std::uint32_t l1 = meas.landmarks[1];
        const std::uint32_t l2 = meas.landmarks[2];
        if (l0 >= n_lm || l1 >= n_lm || l2 >= n_lm) {
            return grad;
        }
        const auto f0 = static_cast<double>(mask.dense[base.landmarks[l0]]);
        const auto f1 = static_cast<double>(mask.dense[base.landmarks[l1]]);
        const auto f2 = static_cast<double>(mask.dense[base.landmarks[l2]]);
        if (f0 == 0.0 && f1 == 0.0 && f2 == 0.0) {
            return grad;
        }
        const Vec3d r0 = lm_rest[l0];
        const Vec3d r1 = lm_rest[l1];
        const Vec3d r2 = lm_rest[l2];
        for (std::size_t m = 0; m < n_modes; ++m) {
            const double step = kCentralDiffSigma * static_cast<double>(base.identity[m].sigma);
            const Vec3d d0 = lm_mode_delta[m][l0] * (f0 * step);
            const Vec3d d1 = lm_mode_delta[m][l1] * (f1 * step);
            const Vec3d d2 = lm_mode_delta[m][l2] * (f2 * step);
            const double vp = eval_measure_points(meas, r0 + d0, r1 + d1, r2 + d2, r0);
            const double vm = eval_measure_points(meas, r0 - d0, r1 - d1, r2 - d2, r0);
            grad[m] = (vp - vm) / (2.0 * kCentralDiffSigma);
        }
        return grad;
    };

    const auto eval_slider_displaced = [&](const FaceMeasure& meas, const RegionMask& mask,
                                           std::span<const double> w) {
        const std::uint32_t l0 = meas.landmarks[0];
        const std::uint32_t l1 = meas.landmarks[1];
        const std::uint32_t l2 = meas.landmarks[2];
        if (l0 >= n_lm || l1 >= n_lm || l2 >= n_lm) {
            return 0.0;
        }
        const auto f0 = static_cast<double>(mask.dense[base.landmarks[l0]]);
        const auto f1 = static_cast<double>(mask.dense[base.landmarks[l1]]);
        const auto f2 = static_cast<double>(mask.dense[base.landmarks[l2]]);
        Vec3d p0 = lm_rest[l0];
        Vec3d p1 = lm_rest[l1];
        Vec3d p2 = lm_rest[l2];
        for (std::size_t m = 0; m < n_modes; ++m) {
            const double s = w[m] * static_cast<double>(base.identity[m].sigma);
            p0 = p0 + (lm_mode_delta[m][l0] * (f0 * s));
            p1 = p1 + (lm_mode_delta[m][l1] * (f1 * s));
            p2 = p2 + (lm_mode_delta[m][l2] * (f2 * s));
        }
        return eval_measure_points(meas, round_f32(p0), round_f32(p1), round_f32(p2), lm_rest[l0]);
    };

    const auto solve_one = [&](std::size_t idx) {
        const RegionMask& family_mask = masks.at(keys[idx]);
        const bool localize = n_modes < families.at(defs[idx].family).size();
        const RegionMask mask =
            build_slider_mask(base, rest, family_mask, measures[idx], keys[idx].side, localize);
        out[idx].vertices = mask.vertices;
        out[idx].falloff = mask.falloff;
        if (n_modes == 0 || mask.vertices.empty()) {
            out[idx].sigma = 0.0;
            return;
        }
        const std::vector<double> g_self = compute_row(measures[idx], mask);
        const double raw_sq = ordered_dot(g_self, g_self);
        const double sigma_raw = std::sqrt(std::max(0.0, raw_sq));
        if (sigma_raw < 1e-3) {
            out[idx].sigma = 0.0;
            return;
        }

        const auto& fam = families.at(defs[idx].family);
        std::vector<std::vector<double>> sibling_rows;
        for (const std::size_t j : fam) {
            if (j == idx) {
                continue;
            }
            std::vector<double> gj = compute_row(measures[j], mask);
            const double j_norm = std::sqrt(std::max(0.0, ordered_dot(gj, gj)));
            if (j_norm >= 1e-4) {
                sibling_rows.push_back(std::move(gj));
            }
        }

        std::vector<std::size_t> affected_tris;
        if (skin_vcount > 0) {
            std::vector<std::uint8_t> seen_tri(skin_tris.size(), 0);
            for (const std::uint32_t v : mask.vertices) {
                if (v >= skin_vcount) {
                    continue;
                }
                for (const std::size_t ti : skin_v_tris[v]) {
                    if (seen_tri[ti] == 0) {
                        seen_tri[ti] = 1;
                        affected_tris.push_back(ti);
                    }
                }
            }
        }
        std::vector<std::uint32_t> affected_verts;
        if (!affected_tris.empty()) {
            std::vector<std::uint8_t> seen_v(skin_vcount, 0);
            for (const std::size_t ti : affected_tris) {
                for (const std::uint32_t v : skin_tris[ti]) {
                    if (seen_v[v] == 0) {
                        seen_v[v] = 1;
                        affected_verts.push_back(v);
                    }
                }
            }
        }

        const std::vector<double> zero_w(n_modes, 0.0);
        const double base_self = eval_slider_displaced(measures[idx], mask, zero_w);
        const auto try_lambda = [&](double lambda_rel, std::vector<double>& out_dir,
                                    double& out_safe_limit) -> bool {
            DenseMatrix a;
            a.rows = static_cast<int>(n_modes);
            a.cols = static_cast<int>(n_modes);
            a.values.assign(n_modes * n_modes, 0.0);
            const double ridge = lambda_rel * std::max(1.0, raw_sq);
            for (std::size_t m = 0; m < n_modes; ++m) {
                a.values[(m * n_modes) + m] = ridge;
            }
            for (const auto& gj : sibling_rows) {
                for (std::size_t r = 0; r < n_modes; ++r) {
                    const double gr = gj[r];
                    if (gr == 0.0) {
                        continue;
                    }
                    for (std::size_t c = 0; c < n_modes; ++c) {
                        a.values[(r * n_modes) + c] += gr * gj[c];
                    }
                }
            }
            const auto u = solve_spd(std::move(a), g_self);
            if (!u) {
                return false;
            }
            const double resp = ordered_dot(g_self, u.value());
            if (resp <= 1e-9 || !std::isfinite(resp)) {
                return false;
            }
            std::vector<double> dir = u.value();
            for (double& v : dir) {
                v /= resp;
            }
            const double dir_norm = std::sqrt(std::max(0.0, ordered_dot(dir, dir)));
            if (dir_norm <= 1e-9 || !std::isfinite(dir_norm)) {
                return false;
            }
            double limit = 3.0 * sigma_raw;
            if (limit < 0.05) {
                return false;
            }
            const auto check_landmarks = [&](double lim) -> bool {
                std::vector<double> w(n_modes, 0.0);
                const double tol = std::max(0.045, 0.025 * lim);
                for (const double sgn : {1.0, -1.0}) {
                    const double target = sgn * lim;
                    for (std::size_t m = 0; m < n_modes; ++m) {
                        w[m] = dir[m] * target;
                    }
                    const double moved = eval_slider_displaced(measures[idx], mask, w) - base_self;
                    if (std::abs(moved - target) > tol) {
                        return false;
                    }
                    for (const std::size_t j : fam) {
                        if (j == idx) {
                            continue;
                        }
                        const double base_j = eval_slider_displaced(measures[j], mask, zero_w);
                        const double moved_j = eval_slider_displaced(measures[j], mask, w) - base_j;
                        if (std::abs(moved_j) > 0.18) {
                            return false;
                        }
                    }
                }
                return true;
            };
            if (!check_landmarks(limit)) {
                double hi = limit;
                double lo = 0.0;
                for (int it = 0; it < 16; ++it) {
                    const double mid = 0.5 * (lo + hi);
                    if (check_landmarks(mid)) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                if (lo < 0.05) {
                    return false;
                }
                limit = lo;
            }
            std::vector<Vec3d> unit_disp(skin_vcount, Vec3d{});
            for (std::size_t m = 0; m < n_modes; ++m) {
                const double scale = dir[m] * static_cast<double>(base.identity[m].sigma);
                if (scale == 0.0) {
                    continue;
                }
                const FaceMode& mode = base.identity[m];
                const std::size_t cnt = std::min(mode.vertices.size(), mode.offsets.size());
                for (std::size_t k = 0; k < cnt; ++k) {
                    const std::uint32_t v = mode.vertices[k];
                    if (v < skin_vcount && mask.dense[v] != 0.0F) {
                        const double w = scale * static_cast<double>(mask.dense[v]);
                        unit_disp[v] = unit_disp[v] + (to_d(mode.offsets[k]) * w);
                    }
                }
            }
            const auto check_tris = [&](double lim) -> bool {
                for (const double ext : {lim, -lim}) {
                    for (const std::size_t ti : affected_tris) {
                        const auto& t = skin_tris[ti];
                        const Vec3d pa = round_f32(to_d(rest[t[0]]) + (unit_disp[t[0]] * ext));
                        const Vec3d pb = round_f32(to_d(rest[t[1]]) + (unit_disp[t[1]] * ext));
                        const Vec3d pc = round_f32(to_d(rest[t[2]]) + (unit_disp[t[2]] * ext));
                        const Vec3d dn = cross_d(pb - pa, pc - pa);
                        const double rn2 = dot_d(skin_rest_normals[ti], skin_rest_normals[ti]);
                        if (dot_d(skin_rest_normals[ti], dn) <= 1e-6 * rn2) {
                            return false;
                        }
                    }
                }
                return true;
            };
            if (!check_tris(limit)) {
                double hi = limit;
                double lo = 0.0;
                for (int it = 0; it < 16; ++it) {
                    const double mid = 0.5 * (lo + hi);
                    if (check_tris(mid)) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                if (lo < 0.05 || !check_landmarks(lo)) {
                    return false;
                }
                limit = lo;
            }
            out_dir = std::move(dir);
            out_safe_limit = limit;
            return true;
        };

        std::vector<double> best_dir;
        double best_safe_limit = 0.0;
        for (const double lam : {1e-7, 1e-6, 1e-5, 1e-4, 1e-3, 1e-2}) {
            std::vector<double> cand_dir;
            double cand_limit = 0.0;
            if (try_lambda(lam, cand_dir, cand_limit) && cand_limit > best_safe_limit) {
                best_safe_limit = cand_limit;
                best_dir = std::move(cand_dir);
                if (best_safe_limit >= 3.0 * sigma_raw * 0.999) {
                    break;
                }
            }
        }
        out[idx].direction = std::move(best_dir);
        out[idx].safe_limit = best_safe_limit;
        out[idx].sigma = best_safe_limit > 0.0 ? sigma_raw : 0.0;
    };

    if (pool != nullptr) {
        pool->parallel_for(n_sliders, solve_one);
    } else {
        for (std::size_t i = 0; i < n_sliders; ++i) {
            solve_one(i);
        }
    }
    return out;
}

}
