#pragma once

#include "slash/command/session.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

// What writing a model as a .glb file made, as model.export and character.sheet report it.
struct ExportedGlb {
    std::string out;            // the .glb file's project path
    std::int64_t bytes = 0;     // its size
    std::string hash;           // the first 12 hex digits of its SHA-256
    std::int64_t triangles = 0; // what the file holds, read back
    std::int64_t nodes = 0;
    std::int64_t skins = 0;
    std::vector<std::string> animations; // the animations' names as the file holds them
    std::vector<std::string> left_out;   // what the model's entity draws that a file can't hold
    bool unchanged = false;              // the file already held these bytes, so nothing was staged
};

// Reads the project's files, for write_glb and delighting.
[[nodiscard]] scene3d::ModelReader project_files(Session& session);

// Whether `path` is a model export can write: any model path, a recipe's "::variant" included.
// A failure says what to give.
[[nodiscard]] Result<void> check_export_path(std::string_view path);

// Whether `out` is a .glb file export may write for the model at `path`: inside the project, and
// not the model's own file, which a write would round-trip through glTF. A failure says what to
// give.
[[nodiscard]] Result<void> check_export_out(Session& session, std::string_view path,
                                            const std::string& out);

// A .glb file made and not yet staged: what it holds, and its bytes.
struct BuiltGlb {
    ExportedGlb info;
    std::string bytes;
};

// What export_glb does but stage the file: checks `path` and `out`, loads the model through the
// session's assets and writes the .glb's bytes. Callers build on a stage of their own made with
// stage_options_seeing, which reads the files the host has staged but not written, then stage
// the bytes on the host.
[[nodiscard]] Result<BuiltGlb> build_glb(Session& session, std::string_view path,
                                         const std::string& out);

// Loads the model at `path` and writes it to the .glb file `out` with its skins and animations,
// staged with its undo (nothing is staged if the file already holds the bytes). The model is
// built on a stage that reads the text the command, or its batch, has staged, so a recipe an
// earlier command of a batch wrote is the one exported; nothing is loaded into the session's
// assets. The model is loaded before `path` and `out` are checked (build_glb runs
// check_export_path and check_export_out), so callers that report a failure by JSON Pointer run
// those checks themselves first. `at` is "/path" when the model doesn't load, else empty. The
// reply's counts and names describe the file read back, so the loop clips carry their "-loop"
// names. `left_out` is "hair" for a character recipe that names a groom, which a Hair3D grows
// strands for, and nothing for its forms ("::skeleton", "::muscles"), which draw none.
[[nodiscard]] Result<ExportedGlb> export_glb(Session& session, std::string_view path,
                                             const std::string& out, std::string& at);

} // namespace slash::command
