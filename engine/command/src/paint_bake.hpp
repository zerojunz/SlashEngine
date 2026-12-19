// Baking a paint stack onto a model held in memory, for commands that make the model themselves.
#pragma once

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

// A file a bake makes, not yet written: its project path and bytes.
struct PaintBakeFile {
    std::string path;
    std::string bytes;
};

// What paint.bake would write for stack painted on model: the textures (<stem>_<output>.png, in
// the stack's output order), then the .standard_material.json pointing at them (<stem>.standard_
// material.json, or the stack's "material"), built from the one in the project if there is one
// and keeping its other fields. Nothing is written or staged: the caller stages the files. The
// stack is a paint stack document, resolved as paint.bake resolves one (what it extends, and its
// parameters at their defaults); its "model" still has to name a model file, but the model baked
// is the one given, not that file, and a stack that paints a sprite fails. Damage states and
// variants are paint.bake's alone.
[[nodiscard]] Result<std::vector<PaintBakeFile>> bake_paint(Session& session,
                                                            const scene3d::Model& model,
                                                            const json::Value& stack,
                                                            std::string_view stem);

} // namespace slash::command
