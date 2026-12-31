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

    std::filesystem::remove_all(project_dir, ec);
    return 0;
}
