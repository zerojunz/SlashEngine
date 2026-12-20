#pragma once

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

struct PaintBakeFile {
    std::string path;
    std::string bytes;
};

[[nodiscard]] Result<std::vector<PaintBakeFile>> bake_paint(Session& session,
                                                            const scene3d::Model& model,
                                                            const json::Value& stack,
                                                            std::string_view stem);

}
