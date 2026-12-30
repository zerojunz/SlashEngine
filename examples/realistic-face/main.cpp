#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdio>
#include <string>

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
    return 0;
}
