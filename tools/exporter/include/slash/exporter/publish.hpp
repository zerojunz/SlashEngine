#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline const std::vector<std::string_view> kStores{"itch", "steam", "epic", "gog"};

inline constexpr std::string_view kButlerApiKey = "BUTLER_API_KEY";
inline constexpr std::string_view kButlerPath = "SLASH_BUTLER_PATH";

inline constexpr std::string_view kSteamUser = "STEAM_USERNAME";
inline constexpr std::string_view kSteamcmdPath = "SLASH_STEAMCMD_PATH";

inline constexpr std::string_view kEpicClientId = "EPIC_CLIENT_ID";
inline constexpr std::string_view kEpicClientSecret = "EPIC_CLIENT_SECRET";
inline constexpr std::string_view kBuildPatchToolPath = "SLASH_BUILDPATCHTOOL_PATH";

inline constexpr std::string_view kGogUser = "GOG_USERNAME";
inline constexpr std::string_view kGogPassword = "GOG_PASSWORD";
inline constexpr std::string_view kGogBranchPassword = "GOG_BRANCH_PASSWORD";
inline constexpr std::string_view kGogPipelineBuilderPath = "SLASH_GOG_PIPELINE_BUILDER_PATH";

struct ItchStore {
    std::string project;
    std::map<std::string, std::string, std::less<>> channels;
};

struct SteamStore {
    std::string app;
    std::map<std::string, std::string, std::less<>> depots;
    std::string branch;
};

struct EpicStore {
    std::string organization;
    std::string product;
    std::map<std::string, std::string, std::less<>> artifacts;
    std::string label;
    std::string sandbox;
};

struct GogStore {
    std::string product;
    std::vector<std::string> presets;
    std::vector<std::string> languages{"en-US"};
    std::string branch;
};

struct Stores {
    std::optional<ItchStore> itch;
    std::optional<SteamStore> steam;
    std::optional<EpicStore> epic;
    std::optional<GogStore> gog;
};

[[nodiscard]] json::Value stores_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_stores(const json::Value& presets);

[[nodiscard]] Stores parse_stores(const json::Value& presets);

[[nodiscard]] std::string itch_channel(std::string_view platform, std::string_view arch = {});

[[nodiscard]] bool steam_takes(std::string_view platform);

[[nodiscard]] std::string_view gog_platform(std::string_view platform);

[[nodiscard]] std::string_view epic_platform(std::string_view platform);

struct PublishOptions {
    std::string store;
    std::string project = ".";
    std::vector<std::string> targets;
    bool upload = false;
    bool build = true;
    std::string engine;
    std::string version;
};

struct PublishResult {
    bool ok = false;
    json::Value json;
};

[[nodiscard]] PublishResult publish_game(const PublishOptions& options);

}
