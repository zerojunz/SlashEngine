#pragma once

#include "slash/command/command.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {
struct FaceBase;
}

namespace slash::command {

class Session;

struct FacePortraitFrame {
    render::Image image;
    std::array<float, 16> view_projection{};
    bool has_camera = false;
    std::string head;
    std::string base_key;
};

void register_face_commands(Registry& registry);

[[nodiscard]] Result<std::shared_ptr<const scene3d::FaceBase>> ensure_face_base(Session& session);

[[nodiscard]] Result<FacePortraitFrame>
render_face_portrait(Session& session, std::string_view face_path, std::string_view view = "front",
                     std::array<std::uint32_t, 2> size = {256, 256},
                     Vec4 background = {0.22F, 0.23F, 0.26F, 1.0F},
                     const std::vector<std::pair<std::string, float>>& expressions = {});

}
