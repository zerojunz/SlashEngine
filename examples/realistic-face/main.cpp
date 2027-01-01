#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_join.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/face.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>

int main() {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    slash::command::Registry commands;
    slash::command::register_builtin_commands(commands);
    slash::exporter::register_export_commands(commands);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::ostringstream tid;
    tid << std::this_thread::get_id();
    const std::string tag = std::to_string(stamp) + "-" + tid.str();
    const std::filesystem::path project_dir =
        std::filesystem::temp_directory_path() / ("slash-example-realistic-face-proj-" + tag);
    std::error_code ec;
    std::filesystem::create_directories(project_dir / "faces", ec);
    std::filesystem::create_directories(project_dir / "characters", ec);
    slash::scene3d::install_standard_head_source();

    slash::command::SessionOptions options;
    options.project_root = project_dir.string();
    options.capture_logs = false;
    options.face_data = "stand_in";
    slash::command::Session session(components, commands, options);

    const slash::command::Reply listed = session.call("data.list", slash::json::Object{});
    if (!listed.ok) {
        std::fprintf(stderr, "data.list failed: %s\n", listed.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::json::Value& value = listed.value;
    std::printf("stand_in: %s\n", value.find("stand_in")->as_bool() ? "true" : "false");
    for (const slash::json::Value& pkg : value.find("packages")->as_array()) {
        std::printf("package: %s %s (%s) installed=%s\n", pkg.find("name")->as_string().c_str(),
                    pkg.find("version")->as_string().c_str(),
                    pkg.find("license")->as_string().c_str(),
                    pkg.find("installed")->as_bool() ? "true" : "false");
    }

    const auto base = slash::scene3d::face_base(true);
    if (!base) {
        std::fprintf(stderr, "face_base failed: %s\n", base.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    slash::scene3d::set_face_base_source(
        [b = base.value()]() -> slash::Result<std::shared_ptr<const slash::scene3d::FaceBase>> {
            return b;
        });
    std::string surfaces;
    for (const slash::scene3d::ModelMaterial& mat : base.value()->rest.materials) {
        surfaces += (surfaces.empty() ? "" : ", ") + mat.name;
    }
    std::printf("base: %s (stand_in=%s)\n", base.value()->key.c_str(),
                base.value()->stand_in ? "true" : "false");
    std::printf("surfaces (%zu): %s\n", base.value()->rest.meshes[0].surfaces.size(),
                surfaces.c_str());
    std::printf("modes: %zu identity, %zu expressions\n", base.value()->identity.size(),
                base.value()->expressions.size());
    std::printf("landmarks: %zu\n", base.value()->landmarks.size());

    const std::filesystem::path cache =
        std::filesystem::temp_directory_path() / ("slash-example-realistic-face-cache-" + tag);
    if (const auto written = slash::scene3d::write_face_base(*base.value(), cache); !written) {
        std::fprintf(stderr, "write_face_base failed: %s\n", written.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto reloaded = slash::scene3d::read_face_base(cache);
    if (!reloaded) {
        std::fprintf(stderr, "read_face_base failed: %s\n", reloaded.error().message.c_str());
        std::filesystem::remove_all(cache, ec);
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto glb_size = std::filesystem::file_size(cache / "base.glb");
    const auto shapes_size = std::filesystem::file_size(cache / "base.shapes.json");
    std::printf("cached: vertices=%zu modes=%zu base.glb=%ju base.shapes.json=%ju\n",
                reloaded.value()->vertex_count(),
                reloaded.value()->identity.size() + reloaded.value()->expressions.size(),
                static_cast<std::uintmax_t>(glb_size), static_cast<std::uintmax_t>(shapes_size));
    std::filesystem::remove_all(cache, ec);

    const std::string hero_json =
        R"({"format":1,"head":"standard","identity":{"mode_00":0.5,"mode_01":-0.25},"regions":{"nose_bridge_height":2,"canthal_tilt_l":3,"canthal_tilt_r":3},"drags":[{"landmark":"nose_base_2","offset_mm":[0,0,2]}]})";
    const std::filesystem::path hero_path = project_dir / "faces" / "hero.face.json";
    if (const auto w = slash::platform::write_file(hero_path.string(), hero_json); !w) {
        std::fprintf(stderr, "write hero face failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }

    slash::json::Value inspect_params = slash::json::Object{};
    inspect_params["face"] = "faces/hero.face.json";
    const slash::command::Reply inspected = session.call("face.inspect", inspect_params);
    if (!inspected.ok) {
        std::fprintf(stderr, "face.inspect failed: %s\n", inspected.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    std::printf("inspect: %s\n",
                slash::json::write(inspected.value, slash::json::Style::Compact).c_str());

    const auto cp_idx = slash::world::face_slider_index("chin_projection");
    const double cp_sigma = (cp_idx && *cp_idx < base.value()->region_sliders.size() &&
                             base.value()->region_sliders[*cp_idx].sigma > 0.0)
                                ? base.value()->region_sliders[*cp_idx].sigma
                                : 1.0;
    const std::string extreme_json =
        std::string(R"({"format":1,"head":"standard","regions":{"chin_projection":)") +
        std::to_string(5.0 * cp_sigma) + "}}";
    if (const auto w = slash::platform::write_file(hero_path.string(), extreme_json); !w) {
        std::fprintf(stderr, "write extreme face failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply warned = session.call("face.inspect", inspect_params);
    if (!warned.ok) {
        std::fprintf(stderr, "face.inspect extreme failed: %s\n", warned.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    for (const slash::json::Value& w : warned.value.find("warnings")->as_array()) {
        std::printf("warning: %s %s\n", w.find("pointer")->as_string().c_str(),
                    w.find("message")->as_string().c_str());
    }

    const std::string hero_char =
        R"({"format":1,"name":"Hero","face":{"head":"standard","regions":{"mouth_width":4}}})";
    const std::filesystem::path char_path = project_dir / "characters" / "hero.character.json";
    if (const auto w = slash::platform::write_file(char_path.string(), hero_char); !w) {
        std::fprintf(stderr, "write hero character failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply placed =
        session.call("character.place",
                     slash::json::parse(
                         R"({"recipe":"characters/hero.character.json","id":"hero","at":[0,0,0]})")
                         .value());
    if (!placed.ok) {
        std::fprintf(stderr, "character.place failed: %s\n", placed.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply checked = session.call("character.check", slash::json::Object{});
    if (!checked.ok) {
        std::fprintf(stderr, "character.check failed: %s\n", checked.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto parsed_char =
        slash::world::parse_character(slash::json::parse(hero_char).value(), {});
    const auto built_head =
        slash::scene3d::build_standard_head(*base.value(), parsed_char.value().face, {});
    const slash::world::StandardHeadInfo info =
        slash::scene3d::standard_head_info(built_head.value());
    std::printf("character: placed=hero check_errors=%zu head=%.3fx%.3fx%.3f neck=%.3f\n",
                checked.value.find("errors")->as_array().size(), static_cast<double>(info.width),
                static_cast<double>(info.height), static_cast<double>(info.depth),
                static_cast<double>(info.neck_radius));
    std::printf("bust_bones: Neck, Head, Jaw, LeftEye, RightEye\n");

    slash::scene3d::StandInScanOptions scan_opts;
    scan_opts.weights = {1.0F, -0.5F, 0.4F};
    scan_opts.rotation_radians = {static_cast<slash::real_t>(0.1),
                                  static_cast<slash::real_t>(-0.05),
                                  static_cast<slash::real_t>(0.02)};
    scan_opts.translation_mm = {static_cast<slash::real_t>(2.0), static_cast<slash::real_t>(-1.0),
                                static_cast<slash::real_t>(3.0)};
    scan_opts.scale = 1.02F;
    scan_opts.noise_mm = 0.02F;
    scan_opts.keep_triangles = 0.9F;
    scan_opts.seed = 3;
    const slash::scene3d::StandInScan scan = slash::scene3d::stand_in_scan(scan_opts);
    const auto scan_glb = slash::scene3d::write_glb(
        scan.scan, "scans/sample.glb", [](std::string_view /*p*/) -> slash::Result<std::string> {
            return slash::make_error(slash::ErrorCode::NotFound, "none");
        });
    if (!scan_glb) {
        std::fprintf(stderr, "write sample scan failed: %s\n", scan_glb.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    std::filesystem::create_directories(project_dir / "scans", ec);
    if (const auto w = slash::platform::write_file((project_dir / "scans" / "sample.glb").string(),
                                                   scan_glb.value());
        !w) {
        std::fprintf(stderr, "save sample scan failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto& lm_names = slash::world::standard_landmark_names();
    slash::json::Value fit_lms = slash::json::Object{};
    for (const std::size_t idx : {std::size_t{8}, std::size_t{30}, std::size_t{36}, std::size_t{45},
                                  std::size_t{48}, std::size_t{54}}) {
        const slash::Vec3 p = scan.landmark_points[idx];
        fit_lms[std::string(lm_names[idx])] = slash::json::Array{
            static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
    }
    slash::json::Value fit_params = slash::json::Object{};
    fit_params["scan"] = "scans/sample.glb";
    fit_params["name"] = "Scanned";
    fit_params["size"] = 128;
    fit_params["delight"] = false;
    fit_params["landmarks"] = std::move(fit_lms);
    const slash::command::Reply fit_reply = session.call("face.fit", fit_params);
    if (!fit_reply.ok) {
        std::fprintf(stderr, "face.fit failed: %s\n", fit_reply.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::json::Value& rep = *fit_reply.value.find("report");
    std::printf("fit: files=%zu mean_mm=%.3f p95_mm=%.3f within_1mm=%.3f unfitted=%lld\n",
                fit_reply.value.find("files")->as_array().size(), rep.find("mean_mm")->as_double(),
                rep.find("p95_mm")->as_double(), rep.find("within_1mm")->as_double(),
                static_cast<long long>(rep.find("unfitted")->as_int()));
    const slash::command::Reply fit_inspect = session.call(
        "face.inspect", slash::json::parse(R"({"face":"faces/scanned.face.json"})").value());
    if (!fit_inspect.ok) {
        std::fprintf(stderr, "face.inspect fitted failed: %s\n", fit_inspect.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::json::Value& fit_id = *fit_inspect.value.find("identity");
    std::printf("fit_inspect: mode_00=%.3f mode_01=%.3f mode_02=%.3f\n",
                fit_id.find("mode_00") != nullptr ? fit_id.find("mode_00")->as_double() : 0.0,
                fit_id.find("mode_01") != nullptr ? fit_id.find("mode_01")->as_double() : 0.0,
                fit_id.find("mode_02") != nullptr ? fit_id.find("mode_02")->as_double() : 0.0);

    slash::json::Array learned_inputs;
    const std::array<std::array<float, 3>, 4> cast_weights = {{
        {1.0F, -0.4F, 0.3F},
        {-0.8F, 0.9F, -0.2F},
        {0.5F, 0.6F, -0.9F},
        {-0.3F, -0.7F, 0.8F},
    }};
    for (std::size_t idx = 0; idx < cast_weights.size(); ++idx) {
        slash::scene3d::StandInScanOptions s_opts;
        s_opts.weights = {cast_weights[idx][0], cast_weights[idx][1], cast_weights[idx][2]};
        s_opts.noise_mm = 0.02F;
        s_opts.keep_triangles = 0.9F;
        s_opts.seed = static_cast<std::uint32_t>(idx + 1U);
        const slash::scene3d::StandInScan sc = slash::scene3d::stand_in_scan(s_opts);
        const std::string sc_rel = "scans/seed_" + std::to_string(idx + 1U) + ".glb";
        const auto sc_glb = slash::scene3d::write_glb(
            sc.scan, sc_rel, [](std::string_view /*p*/) -> slash::Result<std::string> {
                return slash::make_error(slash::ErrorCode::NotFound, "none");
            });
        if (!sc_glb ||
            !slash::platform::write_file((project_dir / sc_rel).string(), sc_glb.value()).ok()) {
            std::fprintf(stderr, "write seed scan failed\n");
            std::filesystem::remove_all(project_dir, ec);
            return 1;
        }
        slash::json::Value lms_obj = slash::json::Object{};
        for (const std::size_t li : {std::size_t{8}, std::size_t{30}, std::size_t{36},
                                     std::size_t{45}, std::size_t{48}, std::size_t{54}}) {
            const slash::Vec3 p = sc.landmark_points[li];
            lms_obj[std::string(lm_names[li])] = slash::json::Array{
                static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
        }
        slash::json::Value fp = slash::json::Object{};
        fp["scan"] = sc_rel;
        fp["name"] = "Seed" + std::to_string(idx + 1U);
        fp["size"] = 64;
        fp["delight"] = false;
        fp["landmarks"] = std::move(lms_obj);
        const slash::command::Reply fr = session.call("face.fit", fp);
        if (!fr.ok) {
            std::fprintf(stderr, "face.fit seed failed: %s\n", fr.message.c_str());
            std::filesystem::remove_all(project_dir, ec);
            return 1;
        }
        learned_inputs.emplace_back(fr.value.find("face")->as_string());
    }
    slash::json::Value learn_params = slash::json::Object{};
    learn_params["faces"] = std::move(learned_inputs);
    learn_params["name"] = "Studio";
    const slash::command::Reply learn_reply = session.call("face.learn", learn_params);
    if (!learn_reply.ok) {
        std::fprintf(stderr, "face.learn failed: %s\n", learn_reply.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto& var_arr = learn_reply.value.find("variance")->as_array();
    std::printf("learn: modes=%lld variance=",
                static_cast<long long>(learn_reply.value.find("modes")->as_int()));
    for (std::size_t i = 0; i < var_arr.size(); ++i) {
        std::printf("%s%.3f", i == 0 ? "" : ",", var_arr[i].as_double());
    }
    std::printf("\n");
    const std::string learned_face =
        R"({"format":1,"head":"standard","shape_space":"faces/studio.shapes.json","identity":{"mode_00":1.0}})";
    if (!slash::platform::write_file((project_dir / "faces" / "studio_hero.face.json").string(),
                                     learned_face)
             .ok()) {
        std::fprintf(stderr, "write studio_hero face failed\n");
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply studio_inspect = session.call(
        "face.inspect", slash::json::parse(R"({"face":"faces/studio_hero.face.json"})").value());
    if (!studio_inspect.ok) {
        std::fprintf(stderr, "face.inspect studio_hero failed: %s\n",
                     studio_inspect.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    std::printf("learned_face: mode_00=%.3f\n",
                studio_inspect.value.find("identity")->find("mode_00")->as_double());

    std::filesystem::remove_all(project_dir, ec);
    return 0;
}
