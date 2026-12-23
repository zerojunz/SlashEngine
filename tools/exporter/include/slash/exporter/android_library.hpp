#pragma once

#include "slash/core/result.hpp"
#include "slash/exporter/xml.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

using ManifestPlaceholders = std::map<std::string, std::string>;

struct AndroidLibrary {
    std::string name;
    std::filesystem::path path;
};

struct LibraryManifest {
    std::string library;
    XmlElement manifest;
};

[[nodiscard]] Result<XmlElement>
merge_android_manifests(XmlElement app, const std::vector<LibraryManifest>& libraries,
                        std::string_view application_id, int min_sdk,
                        const ManifestPlaceholders& placeholders = {});

struct AndroidResources {
    std::vector<std::filesystem::path> folders;
    std::vector<std::string> packages;
    std::vector<std::string> proguard_files;
};

[[nodiscard]] Result<AndroidResources>
add_android_libraries(const std::vector<AndroidLibrary>& libraries,
                      const std::filesystem::path& tree, const std::filesystem::path& work,
                      const std::vector<std::string>& abis, std::string_view application_id,
                      int min_sdk, const std::string& log_path = {},
                      const ManifestPlaceholders& placeholders = {});

}
