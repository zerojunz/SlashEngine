#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::uint32_t kOfpaFormatVersion = 1U;
inline constexpr std::string_view kOfpaManifestFile = "scene.ofpa.json";
inline constexpr std::string_view kOfpaActorsDir = "actors";

struct OfpaActorEntry {
    std::string entity_id;
    std::string relative_path;
    std::string sha256;
};

struct OfpaManifest {
    std::uint32_t format_version = kOfpaFormatVersion;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    json::Value header_fields = json::Object{};
    std::vector<OfpaActorEntry> actors;
};

struct OfpaDiff {
    std::vector<std::string> added;
    std::vector<std::string> modified;
    std::vector<std::string> removed;
};

[[nodiscard]] std::string ofpa_actor_filename(std::string_view entity_id);

[[nodiscard]] Result<OfpaManifest> unpack_scene_to_ofpa(const json::Value& scene_doc,
                                                        const std::filesystem::path& ofpa_dir);

[[nodiscard]] Result<json::Value> pack_ofpa_to_scene(const std::filesystem::path& ofpa_dir);

[[nodiscard]] Result<OfpaManifest> read_ofpa_manifest(const std::filesystem::path& ofpa_dir);

[[nodiscard]] Result<OfpaActorEntry> upsert_ofpa_actor(const std::filesystem::path& ofpa_dir,
                                                       std::string_view entity_id,
                                                       const json::Value& actor_doc);

[[nodiscard]] Result<bool> remove_ofpa_actor(const std::filesystem::path& ofpa_dir,
                                             std::string_view entity_id);

[[nodiscard]] Result<OfpaDiff> diff_ofpa_directories(const std::filesystem::path& base_dir,
                                                     const std::filesystem::path& current_dir);

}
