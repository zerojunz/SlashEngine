#include "slash/core/json.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/shape_space.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/face.hpp"
#include "slash/world/shapes.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace json = slash::json;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::real_t;
using slash::Vec3;

namespace {

std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

double hash_signed(std::uint64_t seed) {
    const std::uint64_t h = splitmix64(seed);
    return (static_cast<double>(h & 0xFFFFFFFFULL) / 2147483648.0) - 1.0;
}

std::vector<double> mode_vector(const scene3d::FaceMode& m, std::size_t vcount) {
    std::vector<double> out(vcount * 3U, 0.0);
    for (std::size_t k = 0; k < m.vertices.size() && k < m.offsets.size(); ++k) {
        const std::uint32_t v = m.vertices[k];
        if (v < vcount) {
            out[(v * 3U) + 0U] = static_cast<double>(m.offsets[k].x);
            out[(v * 3U) + 1U] = static_cast<double>(m.offsets[k].y);
            out[(v * 3U) + 2U] = static_cast<double>(m.offsets[k].z);
        }
    }
    return out;
}

std::vector<std::vector<double>> orthonormalize(std::vector<std::vector<double>> cols) {
    for (std::size_t i = 0; i < cols.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            const double d = slash::ordered_dot(cols[i], cols[j]);
            for (std::size_t k = 0; k < cols[i].size(); ++k) {
                cols[i][k] -= d * cols[j][k];
            }
        }
        const double n = std::sqrt(slash::ordered_dot(cols[i], cols[i]));
        REQUIRE(n > 1e-12);
        for (double& c : cols[i]) {
            c /= n;
        }
    }
    return cols;
}

double principal_subspace_angle_deg(const std::vector<std::vector<double>>& u_raw,
                                    const std::vector<std::vector<double>>& v_raw) {
    const auto u = orthonormalize(u_raw);
    const auto v = orthonormalize(v_raw);
    const std::size_t k = u.size();
    REQUIRE(v.size() == k);
    slash::DenseMatrix m;
    m.rows = static_cast<int>(k);
    m.cols = static_cast<int>(k);
    m.values.assign(k * k, 0.0);
    for (std::size_t i = 0; i < k; ++i) {
        for (std::size_t j = 0; j < k; ++j) {
            m.at(static_cast<int>(i), static_cast<int>(j)) = slash::ordered_dot(u[i], v[j]);
        }
    }
    slash::DenseMatrix mtm;
    mtm.rows = static_cast<int>(k);
    mtm.cols = static_cast<int>(k);
    mtm.values.assign(k * k, 0.0);
    for (std::size_t i = 0; i < k; ++i) {
        for (std::size_t j = 0; j < k; ++j) {
            double s = 0.0;
            for (std::size_t r = 0; r < k; ++r) {
                s += m.at(static_cast<int>(r), static_cast<int>(i)) *
                     m.at(static_cast<int>(r), static_cast<int>(j));
            }
            mtm.at(static_cast<int>(i), static_cast<int>(j)) = s;
        }
    }
    const slash::SymmetricEigen eig = slash::symmetric_eigen(std::move(mtm), 64);
    double min_sv = 1.0;
    for (const double ev : eig.values) {
        min_sv = std::min(min_sv, std::sqrt(std::clamp(ev, 0.0, 1.0)));
    }
    const double sin_a = std::sqrt(std::max(0.0, 1.0 - (min_sv * min_sv)));
    const double rad =
        static_cast<double>(slash::atan2(static_cast<float>(sin_a), static_cast<float>(min_sv)));
    return rad * (180.0 / std::numbers::pi);
}

bool float_bit_eq(float a, float b) {
    std::uint32_t ua = 0;
    std::uint32_t ub = 0;
    std::memcpy(&ua, &a, sizeof(ua));
    std::memcpy(&ub, &b, sizeof(ub));
    return ua == ub;
}

}

TEST_CASE("shape_space: learns 3 planted modes within 2 deg, round-trips bit-exactly, builds head "
          "and refuses wrong base") {
    const auto base = scene3d::stand_in_base();
    const std::size_t vcount = base->vertex_count();
    const std::size_t skin_count = base->rest.meshes[0].surfaces[0].vertices.size();

    std::vector<Vec3> rest;
    rest.reserve(vcount);
    for (const scene3d::ModelSurface& surf : base->rest.meshes[0].surfaces) {
        for (const slash::render::Vertex3D& v : surf.vertices) {
            rest.push_back({static_cast<real_t>(v.position[0]), static_cast<real_t>(v.position[1]),
                            static_cast<real_t>(v.position[2])});
        }
    }

    REQUIRE(base->identity.size() >= 3U);
    std::vector<std::vector<double>> planted = {
        mode_vector(base->identity[0], vcount),
        mode_vector(base->identity[1], vcount),
        mode_vector(base->identity[2], vcount),
    };
    planted = orthonormalize(std::move(planted));

    std::vector<std::vector<Vec3>> fitted(12, rest);
    for (std::size_t s = 0; s < 12U; ++s) {
        const double w0 = 0.60 * hash_signed((s * 17U) + 1U);
        const double w1 = 0.45 * hash_signed((s * 17U) + 2U);
        const double w2 = 0.30 * hash_signed((s * 17U) + 3U);
        for (std::size_t v = 0; v < skin_count; ++v) {
            const double nx = 0.00005 * hash_signed((s * 100003U) + (v * 3U) + 0U);
            const double ny = 0.00005 * hash_signed((s * 100003U) + (v * 3U) + 1U);
            const double nz = 0.00005 * hash_signed((s * 100003U) + (v * 3U) + 2U);
            fitted[s][v].x += static_cast<real_t>((w0 * planted[0][(v * 3U) + 0U]) +
                                                  (w1 * planted[1][(v * 3U) + 0U]) +
                                                  (w2 * planted[2][(v * 3U) + 0U]) + nx);
            fitted[s][v].y += static_cast<real_t>((w0 * planted[0][(v * 3U) + 1U]) +
                                                  (w1 * planted[1][(v * 3U) + 1U]) +
                                                  (w2 * planted[2][(v * 3U) + 1U]) + ny);
            fitted[s][v].z += static_cast<real_t>((w0 * planted[0][(v * 3U) + 2U]) +
                                                  (w1 * planted[1][(v * 3U) + 2U]) +
                                                  (w2 * planted[2][(v * 3U) + 2U]) + nz);
        }
    }

    auto learned = scene3d::learn_shape_space(*base, fitted, 0.995, 64);
    REQUIRE_MESSAGE(learned.ok(), learned.error().message);
    REQUIRE(learned.value().modes.size() == 3U);
    CHECK(learned.value().base_key == base->key);
    CHECK(learned.value().modes[0].name == "mode_00");
    CHECK(learned.value().modes[1].name == "mode_01");
    CHECK(learned.value().modes[2].name == "mode_02");

    const std::vector<std::vector<double>> learned_basis = {
        mode_vector(learned.value().modes[0], vcount),
        mode_vector(learned.value().modes[1], vcount),
        mode_vector(learned.value().modes[2], vcount),
    };
    const double angle_deg = principal_subspace_angle_deg(planted, learned_basis);
    CHECK(angle_deg < 2.0);

    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "slash_shape_space_test";
    fs::remove_all(dir);
    struct Cleanup {
        fs::path p;
        ~Cleanup() { fs::remove_all(p); }
    } cleanup{dir};
    const fs::path sp_json = dir / "cast.shapes.json";
    auto wrote = scene3d::write_shape_space(*base, learned.value(), sp_json.string());
    REQUIRE_MESSAGE(wrote.ok(), wrote.error().message);

    auto raw_text = slash::platform::read_file(sp_json.string());
    REQUIRE(raw_text.ok());
    auto raw_doc = json::parse(raw_text.value());
    REQUIRE(raw_doc.ok());
    CHECK(world::validate_shapes(raw_doc.value()).empty());

    auto reloaded = scene3d::read_shape_space(sp_json.string());
    REQUIRE_MESSAGE(reloaded.ok(), reloaded.error().message);
    CHECK(reloaded.value().base_key == learned.value().base_key);
    REQUIRE(reloaded.value().modes.size() == learned.value().modes.size());
    for (std::size_t m = 0; m < learned.value().modes.size(); ++m) {
        const auto& a = learned.value().modes[m];
        const auto& b = reloaded.value().modes[m];
        CHECK(a.name == b.name);
        CHECK(float_bit_eq(a.sigma, b.sigma));
        REQUIRE(a.vertices == b.vertices);
        REQUIRE(a.offsets.size() == b.offsets.size());
        for (std::size_t k = 0; k < a.offsets.size(); ++k) {
            CHECK(float_bit_eq(slash::to_float(a.offsets[k].x), slash::to_float(b.offsets[k].x)));
            CHECK(float_bit_eq(slash::to_float(a.offsets[k].y), slash::to_float(b.offsets[k].y)));
            CHECK(float_bit_eq(slash::to_float(a.offsets[k].z), slash::to_float(b.offsets[k].z)));
        }
    }

    const scene3d::ModelReader dir_reader = [&](std::string_view p) -> slash::Result<std::string> {
        return slash::platform::read_file((dir / std::string(p)).string());
    };
    world::CharacterFace face;
    face.head = "standard";
    face.shape_space = "cast.shapes.json";
    face.identity = {{"mode_01", 1.0F}};
    auto built = scene3d::build_standard_head(*base, face, dir_reader);
    REQUIRE_MESSAGE(built.ok(), built.error().message);

    double disp_norm_sq = 0.0;
    for (std::size_t v = 0; v < vcount; ++v) {
        const double dx =
            static_cast<double>(built.value().rest[v].x) - static_cast<double>(rest[v].x);
        const double dy =
            static_cast<double>(built.value().rest[v].y) - static_cast<double>(rest[v].y);
        const double dz =
            static_cast<double>(built.value().rest[v].z) - static_cast<double>(rest[v].z);
        disp_norm_sq += (dx * dx) + (dy * dy) + (dz * dz);
    }
    CHECK(std::sqrt(disp_norm_sq) ==
          doctest::Approx(static_cast<double>(learned.value().modes[1].sigma)).epsilon(1e-4));

    scene3d::ShapeSpace other_base_space = learned.value();
    other_base_space.base_key = "different-base-key";
    const fs::path bad_json = dir / "other.shapes.json";
    REQUIRE(scene3d::write_shape_space(*base, other_base_space, bad_json.string()).ok());
    world::CharacterFace wrong_face;
    wrong_face.head = "standard";
    wrong_face.shape_space = "other.shapes.json";
    auto refused = scene3d::build_standard_head(*base, wrong_face, dir_reader);
    CHECK_FALSE(refused.ok());
    CHECK(refused.error().message.find("/shape_space") != std::string::npos);

    json::Value dup_doc = raw_doc.value();
    dup_doc["modes"].as_array()[1]["name"] = "mode_00";
    CHECK_FALSE(world::validate_shapes(dup_doc).empty());

    {
        json::Value high_mode_face = json::Object{};
        high_mode_face["format"] = 1;
        high_mode_face["head"] = "standard";
        high_mode_face["identity"] = json::Object{{"mode_100", 0.5}};
        CHECK(world::validate_face(high_mode_face).empty());
    }

    {
        const std::vector<std::vector<Vec3>> identical(4, rest);
        auto zero_var = scene3d::learn_shape_space(*base, identical, 0.995, 64);
        CHECK_FALSE(zero_var.ok());

        std::vector<std::vector<Vec3>> collinear(5, rest);
        for (std::size_t s = 0; s < 5U; ++s) {
            const double w = static_cast<double>(s) - 2.0;
            for (std::size_t v = 0; v < skin_count; ++v) {
                collinear[s][v].x += static_cast<real_t>(w * 0.4 * planted[0][(v * 3U) + 0U]);
                collinear[s][v].y += static_cast<real_t>(w * 0.4 * planted[0][(v * 3U) + 1U]);
                collinear[s][v].z += static_cast<real_t>(w * 0.4 * planted[0][(v * 3U) + 2U]);
            }
        }
        auto rank1 = scene3d::learn_shape_space(*base, collinear, 0.995, 10);
        REQUIRE_MESSAGE(rank1.ok(), rank1.error().message);
        CHECK(rank1.value().modes.size() == 1U);

        CHECK_FALSE(scene3d::learn_shape_space(*base, collinear, 0.0, 10).ok());
        CHECK_FALSE(scene3d::learn_shape_space(*base, collinear, 1.5, 10).ok());
        CHECK_FALSE(scene3d::learn_shape_space(*base, collinear,
                                               std::numeric_limits<double>::quiet_NaN(), 10)
                        .ok());
        CHECK_FALSE(scene3d::learn_shape_space(*base, collinear, 0.995, 0).ok());
    }

    {
        const fs::path sub_dir = dir / "faces";
        const fs::path mesh_dir = sub_dir / "meshes";
        REQUIRE(slash::platform::create_directories(mesh_dir.string()).ok());
        auto ser = scene3d::serialize_shape_space(*base, learned.value(), "meshes/cast.shapes.glb");
        REQUIRE_MESSAGE(ser.ok(), ser.error().message);
        REQUIRE(
            slash::platform::write_file((sub_dir / "cast.shapes.json").string(), ser.value().first)
                .ok());
        REQUIRE(
            slash::platform::write_file((mesh_dir / "cast.shapes.glb").string(), ser.value().second)
                .ok());
        auto sub_loaded = scene3d::read_shape_space("faces/cast.shapes.json", dir_reader);
        REQUIRE_MESSAGE(sub_loaded.ok(), sub_loaded.error().message);
        CHECK(sub_loaded.value().modes.size() == 3U);
    }

    {
        json::Value mismatch_count = raw_doc.value();
        mismatch_count["modes"].as_array().pop_back();
        const fs::path bad_count = dir / "bad_count.shapes.json";
        REQUIRE(slash::platform::write_file(bad_count.string(), json::write(mismatch_count)).ok());
        CHECK_FALSE(scene3d::read_shape_space(bad_count.string()).ok());

        json::Value mismatch_name = raw_doc.value();
        mismatch_name["modes"].as_array()[0]["name"] = "wrong_name";
        const fs::path bad_name = dir / "bad_name.shapes.json";
        REQUIRE(slash::platform::write_file(bad_name.string(), json::write(mismatch_name)).ok());
        CHECK_FALSE(scene3d::read_shape_space(bad_name.string()).ok());
    }

    {
        scene3d::FaceBase bigger_base = *base;
        bigger_base.rest.meshes[0].surfaces[0].vertices.push_back(
            bigger_base.rest.meshes[0].surfaces[0].vertices.back());
        scene3d::ShapeSpace oob_space;
        oob_space.base_key = base->key;
        scene3d::FaceMode oob_mode;
        oob_mode.name = "mode_00";
        oob_mode.sigma = 0.01F;
        oob_mode.vertices = {static_cast<std::uint32_t>(vcount)};
        oob_mode.offsets = {
            {static_cast<real_t>(1.0F), static_cast<real_t>(0.0F), static_cast<real_t>(0.0F)}};
        oob_space.modes.push_back(std::move(oob_mode));
        const fs::path oob_json = dir / "oob.shapes.json";
        REQUIRE(scene3d::write_shape_space(bigger_base, oob_space, oob_json.string()).ok());
        world::CharacterFace oob_face;
        oob_face.head = "standard";
        oob_face.shape_space = "oob.shapes.json";
        oob_face.identity = {{"mode_00", 1.0F}};
        auto oob_built = scene3d::build_standard_head(*base, oob_face, dir_reader);
        CHECK_FALSE(oob_built.ok());
    }

    {
        scene3d::ShapeSpace with_skin = learned.value();
        scene3d::SkinStatistics stats;
        scene3d::RegionSkin nose;
        nose.pore_mm = 0.28;
        nose.pore_spacing_mm = 0.72;
        nose.colour_spread = 0.04;
        nose.colour_mean = {static_cast<real_t>(0.55), static_cast<real_t>(0.36),
                            static_cast<real_t>(0.27)};
        nose.gloss = 0.64;
        stats.regions.emplace_back("nose", nose);
        with_skin.skin = stats;

        const fs::path skin_json = dir / "with_skin.shapes.json";
        REQUIRE(scene3d::write_shape_space(*base, with_skin, skin_json.string()).ok());
        const auto skin_loaded = scene3d::read_shape_space(skin_json.string());
        REQUIRE_MESSAGE(skin_loaded.ok(), skin_loaded.error().message);
        REQUIRE(skin_loaded.value().skin.has_value());
        REQUIRE(skin_loaded.value().skin->regions.size() == 1U);
        CHECK(skin_loaded.value().skin->regions[0].first == "nose");
        CHECK(skin_loaded.value().skin->regions[0].second.pore_mm == doctest::Approx(0.28));
        CHECK(skin_loaded.value().skin->regions[0].second.pore_spacing_mm == doctest::Approx(0.72));
        CHECK(skin_loaded.value().skin->regions[0].second.colour_spread == doctest::Approx(0.04));
        CHECK(skin_loaded.value().skin->regions[0].second.gloss == doctest::Approx(0.64));
        CHECK(slash::to_float(skin_loaded.value().skin->regions[0].second.colour_mean.x) ==
              doctest::Approx(0.55F));
    }
}
