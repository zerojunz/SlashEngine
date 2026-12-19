#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace slash::scene3d {

inline constexpr std::string_view kBlendSuffix = ".blend";
inline constexpr std::array<std::string_view, 4> kUsdSuffixes{".usd", ".usda", ".usdc", ".usdz"};
inline constexpr std::string_view kAlembicSuffix = ".abc";

[[nodiscard]] bool converts_with_blender(std::string_view path);
[[nodiscard]] std::string_view blender_file_kind(std::string_view path);

struct Blender {
    std::string program;
    int major = 0;
    int minor = 0;
};

[[nodiscard]] Result<Blender> find_blender(std::string_view program = {});

[[nodiscard]] std::string blend_export_script(const Blender& blender, std::string_view source,
                                              std::string_view destination);

[[nodiscard]] std::string blend_build_script(const Blender& blender, std::string_view script,
                                             std::string_view params, std::int64_t seed,
                                             std::string_view destination);

[[nodiscard]] std::string blend_import_path(std::string_view path, std::string_view bytes);

[[nodiscard]] bool is_converted_blend(std::string_view bytes);

struct BlendOptions {
    std::string project_root = ".";
    bool run_blender = true;
    std::string why_not;
    std::string blender;
    int timeout_seconds = 600;
};

[[nodiscard]] Result<std::string> convert_blend(std::string_view path, std::string_view bytes,
                                                const BlendOptions& options);

[[nodiscard]] std::string blend_nodes_script(std::string_view source, std::string_view destination);

[[nodiscard]] Result<std::string> read_blend_nodes(std::string_view path,
                                                   const BlendOptions& options);

struct BlenderScript {
    std::string script;
    std::string params = "{}";
    std::int64_t seed = 0;
    std::string folder;
    std::string name = "build";
    std::string blender;
    int timeout_seconds = 600;
};

struct BlenderBuild {
    std::string glb;
    std::string version;
};

[[nodiscard]] Result<BlenderBuild> run_blender_script(const BlenderScript& job);

using FileRead = std::function<Result<std::string>(std::string_view path)>;

[[nodiscard]] FileRead with_blender(FileRead read, BlendOptions options);

[[nodiscard]] asset::FileSource with_blender(asset::FileSource files, BlendOptions options);

}
