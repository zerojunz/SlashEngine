#pragma once

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/result.hpp"
#include "slash/core/text.hpp"
#include "slash/render/device.hpp"
#include "slash/world/world.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

// What commands that run something on a stage of their own, or bake on a device, set up: the
// entities they name, the sessions they make and the calls they make in them.
namespace slash::command {

// The ID `name` if no entity has it, else the first of name_2, name_3 and so on that is free.
inline std::string free_id(const world::World& world, const std::string& name) {
    if (world.find(name) == entt::null) {
        return name;
    }
    for (int n = 2;; ++n) {
        std::string id = name + "_" + std::to_string(n);
        if (world.find(id) == entt::null) {
            return id;
        }
    }
}

// The invalid-params failure for an `id` no entity has, with the closest ID that exists.
inline Reply unknown_id(const world::World& world, std::string_view id, const std::string& path) {
    std::string message = "no entity has the id " + quoted(id);
    if (const std::string_view hint = closest_match(id, world.ids()); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
    return param_error(code::kInvalidParams, path, message);
}

// What a stage's session may do: what the host's may, but write files, export, call models or
// capture logs. It keeps no work journal or history, since the commands it runs are not the
// host's.
inline SessionOptions stage_options(const Session& host) {
    SessionOptions options = host.options();
    options.capture_logs = false;
    options.write_files = false;
    options.journal = nullptr;
    options.history = nullptr;
    std::erase(options.capabilities, Capability::Build);
    std::erase(options.capabilities, Capability::Network);
    return options;
}

// stage_options, with the text the host's running command (or its batch) has staged and not yet
// written (Session::staged_texts) given as files over the host's own: a stage made with it
// reads a recipe an earlier command of the batch wrote, not what is on disk.
inline SessionOptions stage_options_seeing(const Session& host) {
    SessionOptions options = stage_options(host);
    for (auto& [path, text] : host.staged_texts()) {
        options.files.insert_or_assign(path, std::move(text));
    }
    return options;
}

// What a stage's session may do: what the host's may, but write files, export or capture logs.
// It keeps no work journal or history either.
inline SessionOptions stage_options_with_network(const Session& host) {
    SessionOptions options = host.options();
    options.capture_logs = false;
    options.write_files = false;
    options.journal = nullptr;
    options.history = nullptr;
    std::erase(options.capabilities, Capability::Build);
    return options;
}

// Nothing when the call worked, else its failure, said to be from doing `what`.
inline Result<void> called(const Reply& reply, std::string_view what) {
    if (reply.ok) {
        return {};
    }
    return make_error(ErrorCode::InvalidArgument, std::string(what) + ": " + reply.message);
}

// A device that traces a bake's light on its GPU: the GPU backend SDL picks, else Vulkan, where
// either has ray queries; null where neither does.
inline std::unique_ptr<render::RenderDevice> bake_device() {
    for (const char* driver : {"auto", "vulkan"}) {
        auto made = render::create_device({.window = nullptr, .driver = driver, .debug = false});
        if (made && made.value()->ray_tracing()) {
            return std::move(made).value();
        }
    }
    return nullptr;
}

} // namespace slash::command
