#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/exporter/data.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/painted_face.hpp"
#include "slash/scene3d/skin_statistics.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/face.hpp"
#include "slash/world/painted_skin.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace slash;

double linear_luminance(const Vec3& c) {
    return (0.2126 * static_cast<double>(c.x)) + (0.7152 * static_cast<double>(c.y)) +
           (0.0722 * static_cast<double>(c.z));
}

const scene3d::RegionSkin* find_region(const scene3d::SkinStatistics& stats,
                                       std::string_view name) {
    for (const auto& [rname, rskin] : stats.regions) {
        if (rname == name) {
            return &rskin;
        }
    }
    return nullptr;
}

std::filesystem::path unique_temp_dir(const char* prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::ostringstream tid;
    tid << std::this_thread::get_id();
    return std::filesystem::temp_directory_path() /
           (std::string(prefix) + "-" + std::to_string(stamp) + "-" + tid.str());
}

}

TEST_CASE("skin reflectance responds monotonically to melanin, blood and eumelanin") {
    world::SkinLayers light;
    light.melanin = 0.05F;
    light.eumelanin = 0.7F;
    light.blood = 0.5F;
    const Vec3 light_rgb = world::skin_reflectance(light);
    const double light_lum = linear_luminance(light_rgb);
    CAPTURE(light_lum);
    CHECK(light_lum >= 0.45);
    CHECK(light_lum <= 0.65);

    world::SkinLayers dark = light;
    dark.melanin = 0.9F;
    const double dark_lum = linear_luminance(world::skin_reflectance(dark));
    CAPTURE(dark_lum);
    CHECK(dark_lum < 0.08);

    double prev_lum = 10.0;
    for (int i = 0; i <= 10; ++i) {
        world::SkinLayers l = light;
        l.melanin = static_cast<float>(i) * 0.1F;
        const double lum = linear_luminance(world::skin_reflectance(l));
        CHECK(lum < prev_lum);
        prev_lum = lum;
    }

    double prev_rg = -1.0;
    for (int i = 0; i <= 10; ++i) {
        world::SkinLayers l = light;
        l.melanin = 0.25F;
        l.blood = static_cast<float>(i) * 0.1F;
        const Vec3 rgb = world::skin_reflectance(l);
        const double rg = static_cast<double>(rgb.x) / std::max(static_cast<double>(rgb.y), 1e-6);
        CHECK(rg > prev_rg);
        prev_rg = rg;
    }

    world::SkinLayers low_eu = light;
    low_eu.melanin = 0.35F;
    low_eu.eumelanin = 0.2F;
    world::SkinLayers high_eu = low_eu;
    high_eu.eumelanin = 0.9F;
    const Vec3 rgb_low_eu = world::skin_reflectance(low_eu);
    const Vec3 rgb_high_eu = world::skin_reflectance(high_eu);
    const double rb_low =
        static_cast<double>(rgb_low_eu.x) / std::max(static_cast<double>(rgb_low_eu.z), 1e-6);
    const double rb_high =
        static_cast<double>(rgb_high_eu.x) / std::max(static_cast<double>(rgb_high_eu.z), 1e-6);
    CHECK(rb_high < rb_low);

    std::vector<world::SkinLayers> samples;
    for (const float m : {0.08F, 0.35F, 0.72F}) {
        for (const float b : {0.15F, 0.5F, 0.85F}) {
            world::SkinLayers s;
            s.melanin = m;
            s.eumelanin = 0.7F;
            s.blood = b;
            samples.push_back(s);
            const Vec3 col = world::skin_reflectance(s);
            const world::FaceTone est = world::estimate_tone(col);
            CAPTURE(m);
            CAPTURE(b);
            CAPTURE(est.melanin);
            CAPTURE(est.blood);
            CHECK(std::abs(est.melanin - m) < 0.02F);
            CHECK(std::abs(est.blood - b) < 0.02F);
        }
    }

    std::vector<Vec3> fwd;
    fwd.reserve(samples.size());
    for (const world::SkinLayers& s : samples) {
        fwd.push_back(world::skin_reflectance(s));
    }
    std::vector<Vec3> rev(samples.size());
    for (std::size_t i = samples.size(); i-- > 0;) {
        rev[i] = world::skin_reflectance(samples[i]);
    }
    for (std::size_t i = 0; i < samples.size(); ++i) {
        CHECK(std::bit_cast<std::uint32_t>(to_float(fwd[i].x)) ==
              std::bit_cast<std::uint32_t>(to_float(rev[i].x)));
        CHECK(std::bit_cast<std::uint32_t>(to_float(fwd[i].y)) ==
              std::bit_cast<std::uint32_t>(to_float(rev[i].y)));
        CHECK(std::bit_cast<std::uint32_t>(to_float(fwd[i].z)) ==
              std::bit_cast<std::uint32_t>(to_float(rev[i].z)));
    }
}

TEST_CASE("painted skin produces regional pores, age depth, roughness and thread invariance") {
    const auto base = scene3d::stand_in_base();
    world::CharacterFace face25;
    face25.head = "standard";
    face25.age = 25.0F;
    face25.seed = 11;
    face25.skin.resolution = 512;

    const auto built = scene3d::build_standard_head(*base, face25, {});
    REQUIRE_MESSAGE(built.ok(), built.error().message);
    const world::SkinCanvas canvas = scene3d::skin_canvas(*base, built.value(), 1024);

    jobs::Pool pool0(0);
    jobs::Pool pool4(4);
    const world::PaintedSkin young0 = world::paint_skin(canvas, face25, &pool0);
    const world::PaintedSkin young4 = world::paint_skin(canvas, face25, &pool4);

    CHECK(young0.albedo.pixels == young4.albedo.pixels);
    CHECK(young0.normal.pixels == young4.normal.pixels);
    CHECK(young0.roughness.pixels == young4.roughness.pixels);
    CHECK(young0.cavity.pixels == young4.cavity.pixels);
    CHECK(young0.scatter.pixels == young4.scatter.pixels);

    const scene3d::SkinStatistics stats25 =
        scene3d::measure_skin(*base, built.value(), young0.albedo, young0.cavity, young0.roughness);
    const scene3d::RegionSkin* nose25 = find_region(stats25, "nose");
    const scene3d::RegionSkin* eyes25 = find_region(stats25, "eyes");
    REQUIRE(nose25 != nullptr);
    REQUIRE(eyes25 != nullptr);
    CAPTURE(nose25->pore_mm);
    CAPTURE(eyes25->pore_mm);
    CHECK(nose25->pore_mm > eyes25->pore_mm);

    world::CharacterFace face70 = face25;
    face70.age = 70.0F;
    const world::PaintedSkin old70 = world::paint_skin(canvas, face70, &pool4);
    const scene3d::SkinStatistics stats70 =
        scene3d::measure_skin(*base, built.value(), old70.albedo, old70.cavity, old70.roughness);
    const scene3d::RegionSkin* nose70 = find_region(stats70, "nose");
    REQUIRE(nose70 != nullptr);
    CAPTURE(nose70->pore_mm);
    CHECK(nose70->pore_mm > nose25->pore_mm);

    double cav25_sum = 0.0;
    double cav70_sum = 0.0;
    std::size_t valid_count = 0;
    double forehead_r_sum = 0.0;
    std::size_t forehead_count = 0;
    double cheek_r_sum = 0.0;
    std::size_t cheek_count = 0;
    std::vector<double> lip_cavities;
    for (std::size_t i = 0; i < canvas.texels.size(); ++i) {
        const std::uint8_t reg = canvas.texels[i].region;
        if (reg == 255U) {
            continue;
        }
        const std::size_t off = i * 4U;
        const double c25 = static_cast<double>(young0.cavity.pixels[off]) / 255.0;
        const double c70 = static_cast<double>(old70.cavity.pixels[off]) / 255.0;
        cav25_sum += c25;
        cav70_sum += c70;
        ++valid_count;
        const double rough = static_cast<double>(young0.roughness.pixels[off + 1U]) / 255.0;
        if (reg == static_cast<std::uint8_t>(scene3d::FaceRegion::Forehead)) {
            forehead_r_sum += rough;
            ++forehead_count;
        } else if (reg == static_cast<std::uint8_t>(scene3d::FaceRegion::Cheeks)) {
            cheek_r_sum += rough;
            ++cheek_count;
        } else if (reg == static_cast<std::uint8_t>(scene3d::FaceRegion::Mouth)) {
            lip_cavities.push_back(c25);
        }
    }
    REQUIRE(valid_count > 0U);
    REQUIRE(forehead_count > 0U);
    REQUIRE(cheek_count > 0U);
    REQUIRE(!lip_cavities.empty());

    CHECK((cav70_sum / static_cast<double>(valid_count)) <
          (cav25_sum / static_cast<double>(valid_count)));
    CHECK((forehead_r_sum / static_cast<double>(forehead_count)) <
          (cheek_r_sum / static_cast<double>(cheek_count)));

    double lip_mean = 0.0;
    for (const double v : lip_cavities) {
        lip_mean += v;
    }
    lip_mean /= static_cast<double>(lip_cavities.size());
    double lip_var = 0.0;
    for (const double v : lip_cavities) {
        const double d = v - lip_mean;
        lip_var += d * d;
    }
    lip_var /= static_cast<double>(lip_cavities.size());
    CAPTURE(lip_var);
    CHECK(lip_var < 1e-4);
}

TEST_CASE("marks, fitted map overrides, resolution validation and disk cache work") {
    const auto base = scene3d::stand_in_base();
    world::CharacterFace plain;
    plain.head = "standard";
    plain.seed = 3;
    plain.skin.resolution = 512;

    const auto built_plain = scene3d::build_standard_head(*base, plain, {});
    REQUIRE_MESSAGE(built_plain.ok(), built_plain.error().message);
    const world::SkinCanvas canvas = scene3d::skin_canvas(*base, built_plain.value(), 512);

    world::CharacterFace marked = plain;
    world::FaceMark mole;
    mole.kind = "mole";
    mole.at = "left_cheek";
    mole.amount = 1.0F;
    marked.marks.push_back(mole);

    const world::PaintedSkin plain_maps = world::paint_skin(canvas, plain);
    const world::PaintedSkin marked_maps = world::paint_skin(canvas, marked);

    const auto mapped_lm = world::mark_standard_landmark("left_cheek");
    REQUIRE(mapped_lm.has_value());
    Vec3 lm_pos_mm;
    bool found_lm = false;
    for (const auto& [name, pos] : canvas.landmarks_mm) {
        if (name == *mapped_lm) {
            lm_pos_mm = pos;
            found_lm = true;
            break;
        }
    }
    REQUIRE(found_lm);

    std::size_t near_darkened = 0;
    std::size_t near_total = 0;
    std::size_t far_changed = 0;
    std::size_t far_total = 0;
    for (std::size_t i = 0; i < canvas.texels.size(); ++i) {
        const world::SkinTexel& tx = canvas.texels[i];
        if (tx.region == 255U) {
            continue;
        }
        const double dx = static_cast<double>(tx.position_mm.x - lm_pos_mm.x);
        const double dy = static_cast<double>(tx.position_mm.y - lm_pos_mm.y);
        const double dz = static_cast<double>(tx.position_mm.z - lm_pos_mm.z);
        const double dist = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
        const std::size_t off = i * 4U;
        const int p_sum = plain_maps.albedo.pixels[off] + plain_maps.albedo.pixels[off + 1U] +
                          plain_maps.albedo.pixels[off + 2U];
        const int m_sum = marked_maps.albedo.pixels[off] + marked_maps.albedo.pixels[off + 1U] +
                          marked_maps.albedo.pixels[off + 2U];
        if (dist <= 2.0) {
            ++near_total;
            if (m_sum < p_sum) {
                ++near_darkened;
            }
        } else if (dist >= 5.0) {
            ++far_total;
            if (m_sum != p_sum) {
                ++far_changed;
            }
        }
    }
    CHECK(near_total > 0U);
    CHECK(near_darkened > 0U);
    CHECK(far_total > 0U);
    CHECK(far_changed == 0U);

    {
        render::Image custom_albedo;
        custom_albedo.width = 16;
        custom_albedo.height = 16;
        custom_albedo.pixels.resize(16U * 16U * 4U);
        for (std::size_t i = 0; i < 16U * 16U; ++i) {
            custom_albedo.pixels[(i * 4U) + 0U] = 42U;
            custom_albedo.pixels[(i * 4U) + 1U] = 177U;
            custom_albedo.pixels[(i * 4U) + 2U] = 93U;
            custom_albedo.pixels[(i * 4U) + 3U] = 255U;
        }
        const auto png = render::encode_png(custom_albedo);
        REQUIRE(png.ok());
        const auto decoded = render::decode_image(png.value());
        REQUIRE(decoded.ok());

        world::CharacterFace fitted = plain;
        fitted.maps.albedo = "maps/custom_albedo.png";
        const auto built_fitted = scene3d::build_standard_head(
            *base, fitted, [&](std::string_view p) -> Result<std::string> {
                if (p == "maps/custom_albedo.png") {
                    return png.value();
                }
                return make_error(ErrorCode::NotFound, "missing");
            });
        REQUIRE_MESSAGE(built_fitted.ok(), built_fitted.error().message);
        const scene3d::ModelMaterial& mat = built_fitted.value().model.materials[0];
        REQUIRE(mat.albedo_image >= 0);
        const render::Image& attached =
            built_fitted.value().model.images[static_cast<std::size_t>(mat.albedo_image)].image;
        CHECK(attached.width == decoded.value().width);
        CHECK(attached.height == decoded.value().height);
        CHECK(attached.pixels == decoded.value().pixels);
    }

    {
        const auto bad_doc =
            json::parse(R"({"format":1,"head":"standard","skin":{"resolution":3000}})");
        REQUIRE(bad_doc.ok());
        const auto errs = world::validate_face(bad_doc.value());
        REQUIRE(!errs.empty());
        bool found_res = false;
        for (const auto& err : errs) {
            if (err.path == "/skin/resolution" && err.message.find("512") != std::string::npos &&
                err.message.find("8192") != std::string::npos) {
                found_res = true;
            }
        }
        CHECK(found_res);
    }

    {
        const std::filesystem::path cache_root = unique_temp_dir("slash-painted-skin-cache");
        auto raw_hook = exporter::installed_painted_skin_cache(cache_root);
        int hook_calls = 0;
        int painter_calls = 0;
        scene3d::set_painted_skin_cache(
            [&](std::string_view key, const std::function<Result<world::PaintedSkin>()>& paint)
                -> Result<std::optional<world::PaintedSkin>> {
                ++hook_calls;
                return raw_hook(key, [&]() -> Result<world::PaintedSkin> {
                    ++painter_calls;
                    return paint();
                });
            });
        struct ResetCache {
            std::filesystem::path dir;
            ~ResetCache() {
                scene3d::set_painted_skin_cache({});
                std::error_code ec;
                std::filesystem::remove_all(dir, ec);
            }
        } reset_cache{cache_root};

        const auto bad_res = scene3d::painted_face_maps(*base, built_plain.value(), plain, 3000);
        CHECK_FALSE(bad_res.ok());
        CHECK(bad_res.error().message.find("/skin/resolution") != std::string::npos);

        const auto first = scene3d::painted_face_maps(*base, built_plain.value(), plain, 512);
        REQUIRE_MESSAGE(first.ok(), first.error().message);
        CHECK(hook_calls == 1);
        CHECK(painter_calls == 1);

        const auto second = scene3d::painted_face_maps(*base, built_plain.value(), plain, 512);
        REQUIRE_MESSAGE(second.ok(), second.error().message);
        CHECK(hook_calls == 2);
        CHECK(painter_calls == 1);
        CHECK(first.value().albedo.pixels == second.value().albedo.pixels);
        CHECK(first.value().normal.pixels == second.value().normal.pixels);
        CHECK(first.value().roughness.pixels == second.value().roughness.pixels);
        CHECK(first.value().cavity.pixels == second.value().cavity.pixels);
        CHECK(first.value().scatter.pixels == second.value().scatter.pixels);
    }
}

TEST_CASE("skin statistics recover planted pore sizes, flag outliers and transfer via face.learn") {
    const auto base = scene3d::stand_in_base();
    world::CharacterFace face;
    face.head = "standard";
    face.seed = 1;
    face.skin.resolution = 512;
    const auto built = scene3d::build_standard_head(*base, face, {});
    REQUIRE_MESSAGE(built.ok(), built.error().message);
    jobs::Pool pool(4);
    const world::SkinCanvas canvas = scene3d::skin_canvas(*base, built.value(), 2048);

    const std::vector<std::pair<std::uint8_t, world::SkinRegionTargets>> planted = {
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Nose),
         {.pore_mm = 0.30F, .pore_spacing_mm = 0.85F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Cheeks),
         {.pore_mm = 0.16F, .pore_spacing_mm = 0.55F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Forehead),
         {.pore_mm = 0.20F, .pore_spacing_mm = 0.65F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Chin),
         {.pore_mm = 0.22F, .pore_spacing_mm = 0.70F}},
    };
    const world::PaintedSkin planted_maps = world::paint_skin(canvas, face, &pool, planted);
    const scene3d::SkinStatistics planted_stats = scene3d::measure_skin(
        *base, built.value(), planted_maps.albedo, planted_maps.cavity, planted_maps.roughness);
    const std::array<std::pair<const char*, double>, 4> expected_pores{{
        {"nose", 0.30},
        {"cheeks", 0.16},
        {"forehead", 0.20},
        {"chin", 0.22},
    }};
    for (const auto& [rname, target_mm] : expected_pores) {
        const scene3d::RegionSkin* rs = find_region(planted_stats, rname);
        REQUIRE(rs != nullptr);
        const std::string_view rname_sv(rname);
        CAPTURE(rname_sv);
        CAPTURE(rs->pore_mm);
        CAPTURE(target_mm);
        CHECK(std::abs(rs->pore_mm - target_mm) <= target_mm * 0.15);
    }

    world::CharacterFace face_s1 = face;
    face_s1.seed = 1;
    world::CharacterFace face_s2 = face;
    face_s2.seed = 2;
    const world::PaintedSkin maps_s1 = world::paint_skin(canvas, face_s1, &pool);
    const world::PaintedSkin maps_s2 = world::paint_skin(canvas, face_s2, &pool);
    const scene3d::SkinStatistics stats_s1 = scene3d::measure_skin(
        *base, built.value(), maps_s1.albedo, maps_s1.cavity, maps_s1.roughness);
    const scene3d::SkinStatistics stats_s2 = scene3d::measure_skin(
        *base, built.value(), maps_s2.albedo, maps_s2.cavity, maps_s2.roughness);
    CHECK(scene3d::skin_outside(stats_s1, stats_s2, 0.2).empty());
    CHECK(scene3d::skin_outside(stats_s2, stats_s1, 0.2).empty());

    const std::vector<std::pair<std::uint8_t, world::SkinRegionTargets>> doubled = {
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Forehead),
         {.pore_mm = 0.30F, .pore_spacing_mm = 1.0F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Eyes),
         {.pore_mm = 0.10F, .pore_spacing_mm = 0.60F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Nose),
         {.pore_mm = 0.50F, .pore_spacing_mm = 1.2F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Cheeks),
         {.pore_mm = 0.24F, .pore_spacing_mm = 0.90F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Chin),
         {.pore_mm = 0.36F, .pore_spacing_mm = 1.1F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Neck),
         {.pore_mm = 0.16F, .pore_spacing_mm = 0.80F}},
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Ears),
         {.pore_mm = 0.20F, .pore_spacing_mm = 0.85F}},
    };
    const world::PaintedSkin big_maps = world::paint_skin(canvas, face_s1, &pool, doubled);
    const scene3d::SkinStatistics big_stats = scene3d::measure_skin(
        *base, built.value(), big_maps.albedo, big_maps.cavity, big_maps.roughness);
    const std::vector<std::string> outliers = scene3d::skin_outside(big_stats, stats_s1, 0.2);
    for (const char* pored : {"forehead", "eyes", "nose", "cheeks", "chin", "neck", "ears"}) {
        const std::string want = std::string(pored) + ".pore_mm";
        const bool flagged = std::ranges::find(outliers, want) != outliers.end();
        CAPTURE(want);
        CHECK(flagged);
    }

    const std::filesystem::path proj = unique_temp_dir("slash-learn-skin");
    struct CleanProj {
        std::filesystem::path dir;
        ~CleanProj() {
            scene3d::set_face_base_source({});
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } clean_proj{proj};
    REQUIRE(platform::create_directories((proj / "faces").string()).ok());
    REQUIRE(platform::create_directories((proj / "maps").string()).ok());

    const world::SkinCanvas canvas_1k = scene3d::skin_canvas(*base, built.value(), 1024);
    const std::vector<std::pair<std::uint8_t, world::SkinRegionTargets>> studio_targets = {
        {static_cast<std::uint8_t>(scene3d::FaceRegion::Nose),
         {.pore_mm = 0.35F, .pore_spacing_mm = 0.95F}},
    };
    const world::PaintedSkin studio_maps =
        world::paint_skin(canvas_1k, face_s1, &pool, studio_targets);
    const auto alb_png = render::encode_png(studio_maps.albedo);
    const auto cav_png = render::encode_png(studio_maps.cavity);
    const auto rgh_png = render::encode_png(studio_maps.roughness);
    REQUIRE(alb_png.ok());
    REQUIRE(cav_png.ok());
    REQUIRE(rgh_png.ok());
    REQUIRE(platform::write_file((proj / "maps" / "a.png").string(), alb_png.value()).ok());
    REQUIRE(platform::write_file((proj / "maps" / "c.png").string(), cav_png.value()).ok());
    REQUIRE(platform::write_file((proj / "maps" / "r.png").string(), rgh_png.value()).ok());

    const std::array<std::string, 3> face_files = {"faces/s0.face.json", "faces/s1.face.json",
                                                   "faces/s2.face.json"};
    const std::array<double, 3> w0 = {0.8, -0.6, 0.2};
    const std::array<double, 3> w1 = {0.1, 0.9, -0.7};
    for (std::size_t i = 0; i < 3U; ++i) {
        json::Value fdoc = json::Object{};
        fdoc["format"] = 1;
        fdoc["head"] = "standard";
        fdoc["identity"] = json::Object{{"mode_00", w0[i]}, {"mode_01", w1[i]}};
        fdoc["maps"] = json::Object{
            {"albedo", "maps/a.png"}, {"cavity", "maps/c.png"}, {"roughness", "maps/r.png"}};
        REQUIRE(platform::write_file((proj / face_files[i]).string(), json::write(fdoc)).ok());
    }

    scene3d::set_face_base_source(
        [base]() -> Result<std::shared_ptr<const scene3d::FaceBase>> { return base; });

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions opts;
    opts.project_root = proj.string();
    opts.capture_logs = false;
    opts.face_data = "stand_in";
    command::Session session(components, commands, opts);

    json::Value learn_params = json::Object{};
    learn_params["faces"] = json::Array{face_files[0], face_files[1], face_files[2]};
    learn_params["name"] = "RealSkin";
    const command::Reply rep = session.call("face.learn", learn_params);
    REQUIRE_MESSAGE(rep.ok, rep.message);

    world::CharacterFace tuned;
    tuned.head = "standard";
    tuned.shape_space = "faces/realskin.shapes.json";
    tuned.skin.resolution = 1024;
    tuned.seed = 9;
    const auto reader = [&](std::string_view rel) -> Result<std::string> {
        return platform::read_file((proj / std::string(rel)).string());
    };
    const auto built_tuned = scene3d::build_standard_head(*base, tuned, reader);
    REQUIRE_MESSAGE(built_tuned.ok(), built_tuned.error().message);
    const scene3d::ModelMaterial& tmat = built_tuned.value().model.materials[0];
    REQUIRE(tmat.albedo_image >= 0);
    REQUIRE(tmat.cavity_image >= 0);
    REQUIRE(tmat.roughness_image >= 0);
    const scene3d::SkinStatistics tuned_stats = scene3d::measure_skin(
        *base, built_tuned.value(),
        built_tuned.value().model.images[static_cast<std::size_t>(tmat.albedo_image)].image,
        built_tuned.value().model.images[static_cast<std::size_t>(tmat.cavity_image)].image,
        built_tuned.value().model.images[static_cast<std::size_t>(tmat.roughness_image)].image);
    const scene3d::RegionSkin* tuned_nose = find_region(tuned_stats, "nose");
    REQUIRE(tuned_nose != nullptr);
    CAPTURE(tuned_nose->pore_mm);
    CHECK(std::abs(tuned_nose->pore_mm - 0.35) <= 0.35 * 0.15);

    const scene3d::SkinStatistics from_normal = scene3d::measure_skin(
        *base, built.value(), studio_maps.albedo, studio_maps.normal, studio_maps.roughness);
    const scene3d::RegionSkin* nrm_nose = find_region(from_normal, "nose");
    REQUIRE(nrm_nose != nullptr);
    CHECK(nrm_nose->pore_mm > 0.05);
    CHECK(nrm_nose->gloss > 0.4);
}

TEST_CASE("Painted skin regressions: validation, map errors, cache healing, glTF roundtrip and "
          "boundaries") {
    {
        json::Value bad_str = json::Object{};
        bad_str["format"] = 1;
        bad_str["head"] = "standard";
        bad_str["skin"] = json::Object{{"resolution", "512"}};
        CHECK_FALSE(world::parse_face(bad_str, {}).ok());

        json::Value bad_bool = json::Object{};
        bad_bool["format"] = 1;
        bad_bool["head"] = "standard";
        bad_bool["skin"] = json::Object{{"resolution", true}};
        CHECK_FALSE(world::parse_face(bad_bool, {}).ok());

        json::Value bad_frac = json::Object{};
        bad_frac["format"] = 1;
        bad_frac["head"] = "standard";
        bad_frac["skin"] = json::Object{{"resolution", 512.7}};
        CHECK_FALSE(world::parse_face(bad_frac, {}).ok());
    }

    {
        const world::SkinLayers edge_layers{.melanin = 1.0F, .eumelanin = 0.7F, .blood = 1.0F};
        const Vec3 edge_rgb = world::skin_reflectance(edge_layers);
        const world::FaceTone est = world::estimate_tone(edge_rgb);
        const Vec3 recovered = world::skin_reflectance(world::skin_layers(est, 5U, 30.0F));
        CHECK(std::abs(to_float(recovered.x) - to_float(edge_rgb.x)) < 0.04F);
        CHECK(std::abs(to_float(recovered.y) - to_float(edge_rgb.y)) < 0.04F);
        CHECK(std::abs(to_float(recovered.z) - to_float(edge_rgb.z)) < 0.04F);
    }

    const auto base = scene3d::stand_in_base();
    {
        world::CharacterFace broken;
        broken.head = "standard";
        broken.maps.albedo = "maps/does-not-exist.png";
        const auto reader = [](std::string_view) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "missing file");
        };
        CHECK_FALSE(scene3d::build_standard_head(*base, broken, reader).ok());
        CHECK_FALSE(scene3d::build_standard_head(*base, broken, {}).ok());

        const auto bad_bytes_reader = [](std::string_view) -> Result<std::string> {
            return std::string("not a png");
        };
        CHECK_FALSE(scene3d::build_standard_head(*base, broken, bad_bytes_reader).ok());
    }

    {
        world::CharacterFace face;
        face.head = "standard";
        face.skin.resolution = 512;
        face.seed = 41;
        auto built = scene3d::build_standard_head(*base, face, {});
        REQUIRE_MESSAGE(built.ok(), built.error().message);
        const auto& sm = built.value().model.materials[0];
        REQUIRE(sm.scatter_image >= 0);
        REQUIRE(sm.cavity_image >= 0);
        auto glb = scene3d::write_glb(built.value().model, "head.glb", {});
        REQUIRE_MESSAGE(glb.ok(), glb.error().message);
        auto reloaded = scene3d::load_model(glb.value(), "head.glb", {});
        REQUIRE_MESSAGE(reloaded.ok(), reloaded.error().message);
        REQUIRE_FALSE(reloaded.value().materials.empty());
        const auto& rm = reloaded.value().materials[0];
        CHECK(rm.scatter_image >= 0);
        CHECK(rm.cavity_image >= 0);
        CHECK(rm.standard.look == "skin");
        CHECK(rm.standard.scatter_distance_mm == doctest::Approx(sm.standard.scatter_distance_mm));
        CHECK(rm.standard.subsurface_enabled);
        CHECK(rm.standard.subsurface_strength == doctest::Approx(sm.standard.subsurface_strength));
        CHECK(rm.standard.subsurface_skin_mode);
        CHECK(rm.standard.subsurface_transmittance_enabled);
    }

    {
        const std::filesystem::path cache_root = unique_temp_dir("slash_painted_skin_corrupt");
        struct CleanDir {
            std::filesystem::path dir;
            ~CleanDir() {
                std::error_code ec;
                std::filesystem::remove_all(dir, ec);
            }
        } clean_dir{cache_root};
        const auto cache_fn = exporter::installed_painted_skin_cache(cache_root);
        const std::string key = "corrupt_heal_key";
        const std::filesystem::path corrupt_dir = cache_root / "skin" / key;
        REQUIRE(platform::create_directories(corrupt_dir.string()).ok());
        REQUIRE(platform::write_file((corrupt_dir / "albedo.png").string(), "corrupt").ok());

        world::CharacterFace f;
        f.head = "standard";
        f.skin.resolution = 512;
        auto built = scene3d::build_standard_head(*base, f, {});
        REQUIRE(built.ok());
        const world::SkinCanvas canvas = scene3d::skin_canvas(*base, built.value(), 512);
        int paint_calls = 0;
        const auto paint_cb = [&]() -> Result<world::PaintedSkin> {
            ++paint_calls;
            return world::paint_skin(canvas, f);
        };
        auto first = cache_fn(key, paint_cb);
        REQUIRE_MESSAGE(first.ok(), first.error().message);
        REQUIRE(first.value().has_value());
        CHECK(paint_calls == 1);

        auto second = cache_fn(key, paint_cb);
        REQUIRE_MESSAGE(second.ok(), second.error().message);
        REQUIRE(second.value().has_value());
        CHECK(paint_calls == 1);
    }

    {
        world::CharacterFace young;
        young.head = "standard";
        young.age = 20.0F;
        young.skin.resolution = 512;
        young.seed = 17;
        world::CharacterFace old = young;
        old.age = 75.0F;
        auto built = scene3d::build_standard_head(*base, young, {});
        REQUIRE(built.ok());
        const world::SkinCanvas canvas = scene3d::skin_canvas(*base, built.value(), 512);
        std::vector<std::pair<std::uint8_t, world::SkinRegionTargets>> gloss_only = {
            {static_cast<std::uint8_t>(scene3d::FaceRegion::Nose),
             world::SkinRegionTargets{.roughness = 0.45F}}};
        const world::PaintedSkin p_young = world::paint_skin(canvas, young, nullptr, gloss_only);
        const world::PaintedSkin p_old = world::paint_skin(canvas, old, nullptr, gloss_only);
        CHECK(p_young.cavity.pixels != p_old.cavity.pixels);
    }
}
