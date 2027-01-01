#pragma once

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/result.hpp"
#include "slash/core/text.hpp"
#include "slash/render/device.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace slash::command {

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

inline Reply unknown_id(const world::World& world, std::string_view id, const std::string& path) {
    std::string message = "no entity has the id " + quoted(id);
    if (const std::string_view hint = closest_match(id, world.ids()); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
    return param_error(code::kInvalidParams, path, message);
}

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

inline SessionOptions stage_options_seeing(const Session& host) {
    SessionOptions options = stage_options(host);
    for (auto& [path, text] : host.staged_texts()) {
        options.files.insert_or_assign(path, std::move(text));
    }
    return options;
}

inline SessionOptions stage_options_with_network(const Session& host) {
    SessionOptions options = host.options();
    options.capture_logs = false;
    options.write_files = false;
    options.journal = nullptr;
    options.history = nullptr;
    std::erase(options.capabilities, Capability::Build);
    if (std::ranges::find(options.capabilities, Capability::Edit) == options.capabilities.end()) {
        options.capabilities.push_back(Capability::Edit);
    }
    return options;
}

inline Result<void> called(const Reply& reply, std::string_view what) {
    if (reply.ok) {
        return {};
    }
    return make_error(ErrorCode::InvalidArgument, std::string(what) + ": " + reply.message);
}

inline std::unique_ptr<render::RenderDevice> bake_device() {
    for (const char* driver : {"auto", "vulkan"}) {
        auto made = render::create_device({.window = nullptr, .driver = driver, .debug = false});
        if (made && made.value()->ray_tracing()) {
            return std::move(made).value();
        }
    }
    return nullptr;
}

}
