#include "slash/exporter/template.hpp"

#include "fs_utils.hpp"

#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

bool read_string_array(const json::Value* arr, std::vector<std::string>& out) {
    if (arr == nullptr) {
        return true;
    }
    if (!arr->is_array()) {
        return false;
    }
    out.clear();
    out.reserve(arr->as_array().size());
    for (const json::Value& item : arr->as_array()) {
        if (!item.is_string()) {
            return false;
        }
        out.push_back(item.as_string());
    }
    return true;
}

bool is_regular_non_symlink(const fs::path& full, std::error_code& ec) noexcept {
    ec.clear();
    const fs::file_status st = fs::symlink_status(full, ec);
    return !ec && !fs::is_symlink(st) && fs::is_regular_file(st);
}

}

json::Value template_manifest_to_json(const ExportTemplateManifest& manifest) {
    json::Value doc = json::Object{};
    doc["schema_version"] = static_cast<std::int64_t>(manifest.schema_version);
    doc["engine_version"] = manifest.engine_version;
    doc["target_triple"] = manifest.target_triple;
    doc["config"] = manifest.config;
    doc["abi_hash"] = manifest.abi_hash;

    json::Array archives;
    for (const TemplateArchiveEntry& entry : manifest.archives) {
        json::Value obj = json::Object{};
        obj["path"] = entry.relative_path;
        obj["size"] = entry.size_bytes;
        obj["sha256"] = entry.sha256;
        archives.push_back(std::move(obj));
    }
    doc["archives"] = std::move(archives);

    auto make_str_array = [](const std::vector<std::string>& items) {
        json::Array a;
        for (const std::string& s : items) {
            a.emplace_back(s);
        }
        return a;
    };
    doc["include_dirs"] = make_str_array(manifest.include_dirs);
    doc["compile_definitions"] = make_str_array(manifest.compile_definitions);
    doc["link_flags"] = make_str_array(manifest.link_flags);
    return doc;
}

Result<ExportTemplateManifest> parse_template_manifest(const json::Value& doc) {
    if (!doc.is_object()) {
        return make_error(ErrorCode::InvalidArgument, "template manifest must be a JSON object");
    }
    const std::optional<std::int64_t> ver = detail::read_json_i64(doc.find("schema_version"));
    if (!ver.has_value() || *ver != kTemplateSchemaVersion) {
        return make_error(ErrorCode::InvalidArgument,
                          "unsupported or missing template manifest schema_version");
    }

    auto req_str = [&](std::string_view key, std::string& dst) -> bool {
        const json::Value* v = doc.find(key);
        if (v == nullptr || !v->is_string() || v->as_string().empty()) {
            return false;
        }
        dst = v->as_string();
        return true;
    };

    ExportTemplateManifest out;
    out.schema_version = kTemplateSchemaVersion;
    if (!req_str("engine_version", out.engine_version) ||
        !req_str("target_triple", out.target_triple) || !req_str("config", out.config)) {
        return make_error(ErrorCode::InvalidArgument,
                          "template manifest missing engine_version, target_triple, or config");
    }
    if (const json::Value* abi = doc.find("abi_hash"); abi != nullptr) {
        if (!abi->is_string()) {
            return make_error(ErrorCode::InvalidArgument,
                              "template manifest abi_hash must be a string");
        }
        out.abi_hash = abi->as_string();
    }

    const json::Value* archives = doc.find("archives");
    if (archives == nullptr || !archives->is_array() || archives->as_array().empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "template manifest must contain a non-empty archives array");
    }
    out.archives.reserve(archives->as_array().size());
    for (const json::Value& item : archives->as_array()) {
        if (!item.is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "template archive entry must be an object");
        }
        const json::Value* path = item.find("path");
        const std::optional<std::uint64_t> size = detail::read_json_u64(item.find("size"));
        const json::Value* hash = item.find("sha256");
        if (path == nullptr || !path->is_string() ||
            !detail::is_safe_relative_path(path->as_string()) || !size.has_value() ||
            hash == nullptr || !hash->is_string() ||
            !detail::is_valid_sha256_hex(hash->as_string())) {
            return make_error(ErrorCode::InvalidArgument, "malformed template archive entry");
        }
        out.archives.push_back(
            {.relative_path = path->as_string(), .size_bytes = *size, .sha256 = hash->as_string()});
    }

    if (!read_string_array(doc.find("include_dirs"), out.include_dirs) ||
        !read_string_array(doc.find("compile_definitions"), out.compile_definitions) ||
        !read_string_array(doc.find("link_flags"), out.link_flags)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid include_dirs, compile_definitions, or link_flags array");
    }
    for (const std::string& inc : out.include_dirs) {
        if (!detail::is_safe_relative_path(inc)) {
            return make_error(ErrorCode::InvalidArgument,
                              "unsafe template include_dir path: " + inc);
        }
    }
    return out;
}

Result<ExportTemplateManifest>
package_export_template(const fs::path& template_dir, const std::string& engine_version,
                        const std::string& target_triple, const std::string& config,
                        const std::string& abi_hash,
                        const std::vector<std::string>& archive_relative_paths,
                        const std::vector<std::string>& include_dirs,
                        const std::vector<std::string>& compile_definitions,
                        const std::vector<std::string>& link_flags) {
    if (engine_version.empty() || target_triple.empty() || config.empty() ||
        archive_relative_paths.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "engine_version, target_triple, config, and archives are required");
    }
    ExportTemplateManifest manifest;
    manifest.schema_version = kTemplateSchemaVersion;
    manifest.engine_version = engine_version;
    manifest.target_triple = target_triple;
    manifest.config = config;
    manifest.abi_hash = abi_hash;
    manifest.include_dirs = include_dirs;
    manifest.compile_definitions = compile_definitions;
    manifest.link_flags = link_flags;

    for (const std::string& inc : manifest.include_dirs) {
        if (!detail::is_contained_without_symlinks(template_dir, inc)) {
            return make_error(ErrorCode::InvalidArgument,
                              "unsafe or symlinked template include_dir path: " + inc);
        }
    }

    std::vector<std::string> sorted_paths = archive_relative_paths;
    std::ranges::sort(sorted_paths);
    sorted_paths.erase(std::unique(sorted_paths.begin(), sorted_paths.end()), sorted_paths.end());

    for (const std::string& rel : sorted_paths) {
        if (!detail::is_contained_without_symlinks(template_dir, rel)) {
            return make_error(ErrorCode::InvalidArgument, "unsafe template archive path: " + rel);
        }
        const fs::path full = template_dir / rel;
        std::error_code ec;
        if (!is_regular_non_symlink(full, ec)) {
            return make_error(ErrorCode::NotFound,
                              "template archive is not a regular file: " + rel);
        }
        const auto bytes = platform::read_file(full.string());
        if (!bytes) {
            return make_error(ErrorCode::NotFound,
                              "missing template archive " + rel + ": " + bytes.error().message);
        }
        manifest.archives.push_back({.relative_path = rel,
                                     .size_bytes = static_cast<std::uint64_t>(bytes.value().size()),
                                     .sha256 = sha256_hex(bytes.value())});
    }

    const std::string serialized =
        json::write(template_manifest_to_json(manifest), json::Style::Pretty) + "\n";
    if (const auto wrote = detail::atomic_write_bytes(
            template_dir / std::string(kTemplateManifestFile), serialized);
        !wrote) {
        return wrote.error();
    }
    return manifest;
}

Result<ExportTemplateManifest> validate_export_template(const fs::path& template_dir) {
    const fs::path manifest_path = template_dir / std::string(kTemplateManifestFile);
    std::error_code ec;
    if (!is_regular_non_symlink(manifest_path, ec)) {
        return make_error(ErrorCode::NotFound,
                          "template manifest not found: " + manifest_path.string());
    }
    const auto text = platform::read_file(manifest_path.string());
    if (!text) {
        return make_error(ErrorCode::NotFound,
                          "template manifest not found: " + manifest_path.string());
    }
    const auto parsed_json = json::parse(text.value());
    if (!parsed_json) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid template manifest JSON: " + parsed_json.error().message);
    }
    const auto manifest = parse_template_manifest(parsed_json.value());
    if (!manifest) {
        return manifest.error();
    }
    for (const std::string& inc : manifest.value().include_dirs) {
        if (!detail::is_contained_without_symlinks(template_dir, inc)) {
            return make_error(ErrorCode::InvalidArgument,
                              "unsafe or symlinked template include_dir path: " + inc);
        }
    }
    for (const TemplateArchiveEntry& entry : manifest.value().archives) {
        if (!detail::is_contained_without_symlinks(template_dir, entry.relative_path)) {
            return make_error(ErrorCode::InvalidArgument,
                              "unsafe or symlinked template archive path: " + entry.relative_path);
        }
        const fs::path full = template_dir / entry.relative_path;
        if (!is_regular_non_symlink(full, ec)) {
            return make_error(ErrorCode::NotFound,
                              "template archive is not a regular file: " + entry.relative_path);
        }
        const auto bytes = platform::read_file(full.string());
        if (!bytes) {
            return make_error(ErrorCode::NotFound,
                              "missing template archive " + entry.relative_path);
        }
        if (static_cast<std::uint64_t>(bytes.value().size()) != entry.size_bytes) {
            return make_error(ErrorCode::InvalidArgument,
                              "template archive size mismatch for " + entry.relative_path);
        }
        if (sha256_hex(bytes.value()) != entry.sha256) {
            return make_error(ErrorCode::InvalidArgument,
                              "template archive checksum mismatch for " + entry.relative_path);
        }
    }
    return manifest;
}

std::vector<InstalledTemplate> list_export_templates(const fs::path& cache_root) {
    std::vector<InstalledTemplate> out;
    std::error_code ec;
    if (!fs::exists(cache_root, ec) || ec || !fs::is_directory(cache_root, ec) || ec) {
        return out;
    }
    std::vector<fs::path> candidates;
    ec.clear();
    if (fs::exists(cache_root / std::string(kTemplateManifestFile), ec) && !ec) {
        candidates.push_back(cache_root);
    }
    ec.clear();
    auto it = fs::directory_iterator(cache_root, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code entry_ec;
        if (it->is_directory(entry_ec) && !entry_ec &&
            fs::exists(it->path() / std::string(kTemplateManifestFile), entry_ec) && !entry_ec) {
            candidates.push_back(it->path());
        }
    }
    std::ranges::sort(candidates);
    for (const fs::path& dir : candidates) {
        InstalledTemplate item;
        item.directory = dir;
        auto checked = validate_export_template(dir);
        if (checked) {
            item.manifest = std::move(checked).value();
            item.valid = true;
        } else {
            item.valid = false;
            item.error = checked.error().message;
        }
        out.push_back(std::move(item));
    }
    return out;
}

std::optional<InstalledTemplate> find_matching_export_template(const fs::path& cache_root,
                                                               std::string_view target_triple,
                                                               std::string_view config,
                                                               std::string_view engine_version,
                                                               std::string_view abi_hash) {
    for (InstalledTemplate& candidate : list_export_templates(cache_root)) {
        if (!candidate.valid) {
            continue;
        }
        if (candidate.manifest.target_triple != target_triple ||
            candidate.manifest.config != config) {
            continue;
        }
        if (!engine_version.empty() && candidate.manifest.engine_version != engine_version) {
            continue;
        }
        if (!abi_hash.empty() && candidate.manifest.abi_hash != abi_hash) {
            continue;
        }
        return std::move(candidate);
    }
    return std::nullopt;
}

}
