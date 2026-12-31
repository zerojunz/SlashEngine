#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/world/face.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace scene3d = slash::scene3d;
namespace world = slash::world;
namespace fs = std::filesystem;
using slash::real_t;
using slash::Vec3;

namespace {

std::vector<Vec3> apply_slider(const scene3d::FaceBase& base, const scene3d::RegionSlider& slider,
                               double amount) {
    std::vector<Vec3> pos = scene3d::base_rest_positions(base);
    if (slider.sigma <= 0.0 || slider.direction.empty()) {
        return pos;
    }
    std::vector<float> dense_falloff(pos.size(), 0.0F);
    for (std::size_t i = 0; i < slider.vertices.size() && i < slider.falloff.size(); ++i) {
        dense_falloff[slider.vertices[i]] = slider.falloff[i];
    }
    for (std::size_t m = 0; m < base.identity.size() && m < slider.direction.size(); ++m) {
        const double scale =
            amount * slider.direction[m] * static_cast<double>(base.identity[m].sigma);
        if (scale == 0.0) {
            continue;
        }
        const auto& mode = base.identity[m];
        for (std::size_t k = 0; k < mode.vertices.size() && k < mode.offsets.size(); ++k) {
            const std::uint32_t v = mode.vertices[k];
            const float f = dense_falloff[v];
            if (f == 0.0F) {
                continue;
            }
            const double w = scale * static_cast<double>(f);
            pos[v].x = static_cast<real_t>(static_cast<double>(pos[v].x) +
                                           (static_cast<double>(mode.offsets[k].x) * w));
            pos[v].y = static_cast<real_t>(static_cast<double>(pos[v].y) +
                                           (static_cast<double>(mode.offsets[k].y) * w));
            pos[v].z = static_cast<real_t>(static_cast<double>(pos[v].z) +
                                           (static_cast<double>(mode.offsets[k].z) * w));
        }
    }
    return pos;
}

}

TEST_CASE("face sliders: stand-in sliders decouple within families and leave outside vertices "
          "untouched") {
    const auto base = scene3d::stand_in_base();
    REQUIRE(base != nullptr);
    REQUIRE(base->region_sliders.size() == world::face_sliders().size());

    const std::vector<Vec3> rest = scene3d::base_rest_positions(*base);
    const std::vector<double> mean = scene3d::measure_face(*base, rest);
    REQUIRE(mean.size() == 147);

    std::size_t available_count = 0;
    std::size_t unavailable_count = 0;
    bool nose_bridge_checked = false;
    bool mouth_width_checked = false;

    for (std::size_t i = 0; i < base->region_sliders.size(); ++i) {
        const scene3d::RegionSlider& slider = base->region_sliders[i];
        if (slider.sigma <= 0.0) {
            ++unavailable_count;
            continue;
        }
        ++available_count;

        const double amount = std::min(3.0 * slider.sigma, slider.safe_limit);
        REQUIRE(slider.safe_limit > 0.0);
        REQUIRE(slider.safe_limit <= (3.0 * slider.sigma) + 1e-9);
        for (const double sgn : {1.0, -1.0}) {
            const double target = sgn * amount;
            const std::vector<Vec3> moved = apply_slider(*base, slider, target);
            const std::vector<double> after = scene3d::measure_face(*base, moved);
            const double delta = after[i] - mean[i];
            const double tol = std::max(0.05, 0.03 * amount);
            CHECK_MESSAGE(std::abs(delta - target) <= tol,
                          slider.name << " delta=" << delta << " target=" << target);

            for (std::size_t j = 0; j < base->region_sliders.size(); ++j) {
                if (j != i && base->region_sliders[j].family == slider.family) {
                    CHECK_MESSAGE(std::abs(after[j] - mean[j]) <= 0.2,
                                  slider.name << " at " << target << " leaked into "
                                              << base->region_sliders[j].name << " by "
                                              << (after[j] - mean[j]));
                }
            }

            if (sgn > 0.0) {
                std::vector<bool> in_region(rest.size(), false);
                for (const std::uint32_t v : slider.vertices) {
                    in_region[v] = true;
                }
                for (std::size_t v = 0; v < rest.size(); ++v) {
                    if (!in_region[v]) {
                        CHECK(moved[v].x == rest[v].x);
                        CHECK(moved[v].y == rest[v].y);
                        CHECK(moved[v].z == rest[v].z);
                    }
                }
            }
        }

        if (slider.name == "nose_bridge_height") {
            nose_bridge_checked = true;
            const std::vector<Vec3> moved1 = apply_slider(*base, slider, 1.0);
            const std::vector<double> after1 = scene3d::measure_face(*base, moved1);
            CHECK(after1[i] - mean[i] == doctest::Approx(1.0).epsilon(0.03));
            for (std::size_t j = 0; j < base->region_sliders.size(); ++j) {
                if (j != i && base->region_sliders[j].family == "nose") {
                    CHECK_MESSAGE(std::abs(after1[j] - mean[j]) < 0.2,
                                  "nose_bridge_height +1 leaked into "
                                      << base->region_sliders[j].name << " by "
                                      << (after1[j] - mean[j]) << " (sigma=" << slider.sigma
                                      << ")");
                }
            }
        }
        if (slider.name == "mouth_width") {
            mouth_width_checked = true;
        }
    }

    INFO("stand-in available sliders: " << available_count
                                        << ", unavailable: " << unavailable_count);
    CHECK(available_count > 0);
    CHECK(unavailable_count > 0);
    CHECK(nose_bridge_checked);
    CHECK(mouth_width_checked);
}

TEST_CASE("face sliders: deterministic across thread counts and cache round trip") {
    const auto base = scene3d::stand_in_base();
    slash::jobs::Pool p0(0);
    slash::jobs::Pool p4(4);
    const auto s0 = scene3d::build_region_sliders(*base, &p0);
    const auto s4 = scene3d::build_region_sliders(*base, &p4);
    REQUIRE(s0.size() == s4.size());
    for (std::size_t i = 0; i < s0.size(); ++i) {
        CHECK(s0[i].name == s4[i].name);
        CHECK(std::memcmp(&s0[i].sigma, &s4[i].sigma, sizeof(double)) == 0);
        CHECK(std::memcmp(&s0[i].safe_limit, &s4[i].safe_limit, sizeof(double)) == 0);
        REQUIRE(s0[i].direction.size() == s4[i].direction.size());
        if (!s0[i].direction.empty()) {
            CHECK(std::memcmp(s0[i].direction.data(), s4[i].direction.data(),
                              s0[i].direction.size() * sizeof(double)) == 0);
        }
        CHECK(s0[i].vertices == s4[i].vertices);
        REQUIRE(s0[i].falloff.size() == s4[i].falloff.size());
        if (!s0[i].falloff.empty()) {
            CHECK(std::memcmp(s0[i].falloff.data(), s4[i].falloff.data(),
                              s0[i].falloff.size() * sizeof(float)) == 0);
        }
    }

    const fs::path dir = fs::temp_directory_path() / "slash-test-face-sliders-cache";
    std::error_code ec;
    fs::remove_all(dir, ec);
    REQUIRE(scene3d::write_face_base(*base, dir.string()).ok());
    const auto reloaded = scene3d::read_face_base(dir.string());
    REQUIRE(reloaded.ok());
    REQUIRE(reloaded.value()->region_sliders.size() == base->region_sliders.size());
    for (std::size_t i = 0; i < base->region_sliders.size(); ++i) {
        const auto& a = base->region_sliders[i];
        const auto& b = reloaded.value()->region_sliders[i];
        CHECK(a.name == b.name);
        CHECK(std::memcmp(&a.sigma, &b.sigma, sizeof(double)) == 0);
        CHECK(std::memcmp(&a.safe_limit, &b.safe_limit, sizeof(double)) == 0);
        REQUIRE(a.direction.size() == b.direction.size());
        if (!a.direction.empty()) {
            CHECK(std::memcmp(a.direction.data(), b.direction.data(),
                              a.direction.size() * sizeof(double)) == 0);
        }
        CHECK(a.vertices == b.vertices);
        REQUIRE(a.falloff.size() == b.falloff.size());
        if (!a.falloff.empty()) {
            CHECK(std::memcmp(a.falloff.data(), b.falloff.data(),
                              a.falloff.size() * sizeof(float)) == 0);
        }
    }

    REQUIRE(slash::platform::write_file((dir / "regions.json").string(), "[]").ok());
    CHECK_FALSE(scene3d::read_face_base(dir.string()).ok());

    REQUIRE(scene3d::write_face_base(*base, dir.string()).ok());
    const auto raw_reg = slash::platform::read_file((dir / "regions.json").string());
    REQUIRE(raw_reg.ok());
    auto reg_doc = slash::json::parse(raw_reg.value());
    REQUIRE(reg_doc.ok());
    reg_doc.value().as_array()[0]["axis"].as_array()[0] = "bad";
    REQUIRE(slash::platform::write_file((dir / "regions.json").string(),
                                        slash::json::write(reg_doc.value()))
                .ok());
    CHECK_FALSE(scene3d::read_face_base(dir.string()).ok());

    REQUIRE(scene3d::write_face_base(*base, dir.string()).ok());
    auto reg_doc2 = slash::json::parse(raw_reg.value());
    REQUIRE(reg_doc2.ok());
    for (auto& item : reg_doc2.value().as_array()) {
        if (!item["falloff"].as_array().empty()) {
            item["falloff"].as_array()[0] = 1.5;
            break;
        }
    }
    REQUIRE(slash::platform::write_file((dir / "regions.json").string(),
                                        slash::json::write(reg_doc2.value()))
                .ok());
    CHECK_FALSE(scene3d::read_face_base(dir.string()).ok());

    REQUIRE(scene3d::write_face_base(*base, dir.string()).ok());
    auto reg_doc3 = slash::json::parse(raw_reg.value());
    REQUIRE(reg_doc3.ok());
    reg_doc3.value().as_array()[0]["axis"].as_array()[0] = 1e300;
    REQUIRE(slash::platform::write_file((dir / "regions.json").string(),
                                        slash::json::write(reg_doc3.value()))
                .ok());
    CHECK_FALSE(scene3d::read_face_base(dir.string()).ok());

    REQUIRE(scene3d::write_face_base(*base, dir.string()).ok());
    auto reg_doc4 = slash::json::parse(raw_reg.value());
    REQUIRE(reg_doc4.ok());
    for (auto& item : reg_doc4.value().as_array()) {
        if (item["sigma"].as_double() > 0.0) {
            item["safe_limit"] = (3.0 * item["sigma"].as_double()) + 1.0;
            break;
        }
    }
    REQUIRE(slash::platform::write_file((dir / "regions.json").string(),
                                        slash::json::write(reg_doc4.value()))
                .ok());
    CHECK_FALSE(scene3d::read_face_base(dir.string()).ok());

    REQUIRE(scene3d::write_face_base(*base, dir.string()).ok());
    auto reg_doc5 = slash::json::parse(raw_reg.value());
    REQUIRE(reg_doc5.ok());
    for (auto& item : reg_doc5.value().as_array()) {
        if (item["sigma"].as_double() > 0.0) {
            item["safe_limit"] = 0.0;
            break;
        }
    }
    REQUIRE(slash::platform::write_file((dir / "regions.json").string(),
                                        slash::json::write(reg_doc5.value()))
                .ok());
    CHECK_FALSE(scene3d::read_face_base(dir.string()).ok());

    fs::remove_all(dir, ec);
}
