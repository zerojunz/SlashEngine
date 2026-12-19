#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer::unity {

struct Build {
    std::filesystem::path root;
    std::filesystem::path data;
    std::filesystem::path web_data;
    std::vector<std::filesystem::path> web_files;
    std::string platform;
    std::string backend;
    bool package = false;
};

[[nodiscard]] std::optional<Build> find_build(const std::filesystem::path& source);

[[nodiscard]] std::string file_unity_version(std::string_view header);

[[nodiscard]] bool encrypted_bundle(std::string_view header);

[[nodiscard]] Result<std::string> decompress_web_data(std::string_view bytes);

struct WebFile {
    std::string name;
    std::string_view data;
};

[[nodiscard]] Result<std::vector<WebFile>> read_web_data(std::string_view bytes);

struct UnpackOptions {
    std::string assetripper;
    std::filesystem::path work;
    int start_timeout = 120;
};

struct UnpackedBuild {
    std::filesystem::path project;
    json::Value report;
};

[[nodiscard]] Result<UnpackedBuild> unpack_build(const Build& build, const UnpackOptions& options);

[[nodiscard]] std::string_view package_script_guid(std::string_view space, std::string_view name);

}
