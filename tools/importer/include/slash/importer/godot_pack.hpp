#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/importer/godot_text.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer::godot {

struct UnpackedGame {
    std::map<std::string, std::string> files;
    json::Value report;
};

[[nodiscard]] Result<UnpackedGame> unpack_game(std::string_view bytes);

[[nodiscard]] Result<std::string> detokenize_gdscript(std::string_view bytes, int tab_size = 4);

struct TokenOptions {
    std::uint32_t version = 101;
    int tab_size = 4;
    bool compress = true;
};

[[nodiscard]] Result<std::string> tokenize_gdscript(std::string_view source,
                                                    const TokenOptions& options = {});

struct ResourceOptions {
    std::string path{}; // NOLINT(readability-redundant-member-init)
    bool compress = false;
};

[[nodiscard]] Result<std::string> write_binary_resource(const std::vector<Section>& sections,
                                                        const ResourceOptions& options = {});

[[nodiscard]] Result<std::string> write_project_binary(const std::vector<Section>& sections);

struct PackOptions {
    std::uint32_t format = 3;
    std::uint32_t major = 4;
    std::uint32_t minor = 5;
    std::uint32_t patch = 0;
    std::uint32_t flags = 0;
    std::map<std::string, std::uint32_t> file_flags{}; // NOLINT(readability-redundant-member-init)
    std::string executable{};                          // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] std::string write_pack(const std::map<std::string, std::string>& files,
                                     const PackOptions& options = {});

struct ExportOptions {
    bool binary_resources = true;
    bool script_tokens = true;
    TokenOptions tokens{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] Result<std::map<std::string, std::string>>
export_project(const std::map<std::string, std::string>& project,
               const ExportOptions& options = {});

}
