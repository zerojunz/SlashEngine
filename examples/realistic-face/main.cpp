#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_join.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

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

    slash::command::SessionOptions options;
    options.capture_logs = false;
    options.face_data = "stand_in";
    slash::command::Session session(components, commands, options);

    const slash::command::Reply listed = session.call("data.list", slash::json::Object{});
    if (!listed.ok) {
        std::fprintf(stderr, "data.list failed: %s\n", listed.message.c_str());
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
        return 1;
    }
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

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::ostringstream tid;
    tid << std::this_thread::get_id();
    const std::filesystem::path cache =
        std::filesystem::temp_directory_path() /
        ("slash-example-realistic-face-cache-" + std::to_string(stamp) + "-" + tid.str());
    if (const auto written = slash::scene3d::write_face_base(*base.value(), cache); !written) {
        std::fprintf(stderr, "write_face_base failed: %s\n", written.error().message.c_str());
        return 1;
    }
    const auto reloaded = slash::scene3d::read_face_base(cache);
    if (!reloaded) {
        std::fprintf(stderr, "read_face_base failed: %s\n", reloaded.error().message.c_str());
        return 1;
    }
    const auto glb_size = std::filesystem::file_size(cache / "base.glb");
    const auto shapes_size = std::filesystem::file_size(cache / "base.shapes.json");
    std::printf("cached: vertices=%zu modes=%zu base.glb=%ju base.shapes.json=%ju\n",
                reloaded.value()->vertex_count(),
                reloaded.value()->identity.size() + reloaded.value()->expressions.size(),
                static_cast<std::uintmax_t>(glb_size), static_cast<std::uintmax_t>(shapes_size));
    std::error_code ec;
    std::filesystem::remove_all(cache, ec);
    return 0;
}
