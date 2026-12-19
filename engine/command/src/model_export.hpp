#pragma once

#include "slash/command/session.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

struct ExportedGlb {
    std::string out;
    std::int64_t bytes = 0;
    std::string hash;
    std::int64_t triangles = 0;
    std::int64_t nodes = 0;
    std::int64_t skins = 0;
    std::vector<std::string> animations;
    std::vector<std::string> left_out;
    bool unchanged = false;
};

[[nodiscard]] scene3d::ModelReader project_files(Session& session);

[[nodiscard]] Result<void> check_export_path(std::string_view path);

[[nodiscard]] Result<void> check_export_out(Session& session, std::string_view path,
                                            const std::string& out);

struct BuiltGlb {
    ExportedGlb info;
    std::string bytes;
};

[[nodiscard]] Result<BuiltGlb> build_glb(Session& session, std::string_view path,
                                         const std::string& out);

[[nodiscard]] Result<ExportedGlb> export_glb(Session& session, std::string_view path,
                                             const std::string& out, std::string& at);

}
