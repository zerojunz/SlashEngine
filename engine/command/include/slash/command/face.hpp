#pragma once

#include "slash/command/command.hpp"
#include "slash/core/result.hpp"

#include <memory>

namespace slash::scene3d {
struct FaceBase;
}

namespace slash::command {

class Session;

void register_face_commands(Registry& registry);

[[nodiscard]] Result<std::shared_ptr<const scene3d::FaceBase>> ensure_face_base(Session& session);

}
