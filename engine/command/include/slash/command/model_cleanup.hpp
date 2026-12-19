#pragma once

#include "slash/command/command.hpp"
#include "slash/scene3d/cleanup.hpp"

#include <string>
#include <string_view>

namespace slash::command {

void register_model_cleanup_commands(Registry& registry);

struct CleanupRequest {
    scene3d::CleanupOptions options;
    std::string budget;
};

[[nodiscard]] json::Object cleanup_properties();

[[nodiscard]] Reply read_cleanup(Session& session, const json::Value& params,
                                 const std::string& out, std::string_view at,
                                 CleanupRequest& request);

[[nodiscard]] Reply clean_up(const CleanupRequest& request, scene3d::Model& model,
                             std::string_view at, std::string_view path_at,
                             scene3d::CleanupReport& report);

[[nodiscard]] json::Value cleanup_result(const CleanupRequest& request,
                                         const scene3d::CleanupReport& report,
                                         const scene3d::Model& model);

}
