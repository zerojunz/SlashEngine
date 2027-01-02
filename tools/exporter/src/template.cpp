#include "slash/exporter/template.hpp"

#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

std::atomic<std::uint64_t> g_temp_seq{1};

bool is_safe_relative_path(std::string_view rel) noexcept {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\') {
        return false;
    }
    if (rel.size() >= 2U && rel[1] == ':') {
        return false;
    }
    std::size_t pos = 0;
    while (pos < rel.size()) {
        const std::size_t slash = rel.find_first_of("/\\", pos);
        const std::size_t end = slash == std::string_view::npos ? rel.size() : slash;
        const std::string_view seg = rel.substr(pos, end - pos);
        if (seg.empty() || seg == "." || seg == "..") {
            return false;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1U;
    }
    return true;
}

Result<void> atomic_write_text(const fs::path& target, std::string_view content) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure, "failed to create directory for " +
                                                          target.string() + ": " + ec.message());
    }
    const std::uint64_t seq = g_temp_seq.fetch_add(1U, std::memory_order_relaxed);
    const fs::path tmp =
        target.parent_path() / (target.filename().string() + ".tmp." + std::to_string(seq));
    if (auto wrote = platform::write_file(tmp.string(), content); !wrote) {
        return wrote.error();
    }
    if (auto moved = platform::rename_file(tmp.string(), target.string()); !moved) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return moved.error();
    }
    return {};
}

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
        obj["size"] = static_cast<std::int64_t>(entry.size_bytes);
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
    const json::Value* ver = doc.find("schema_version");
    if (ver == nullptr || !ver->is_number()) {
        return make_error(ErrorCode::InvalidArgument, "template manifest missing schema_version");
    }
    const double raw_ver = ver->as_double();
    if (!std::isfinite(raw_ver) || std::trunc(raw_ver) != raw_ver ||
        static_cast<int>(raw_ver) != kTemplateSchemaVersion) {
        return make_error(ErrorCode::InvalidArgument,
                          "unsupported template manifest schema_version");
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
        const json::Value* size = item.find("size");
        const json::Value* hash = item.find("sha256");
        if (path == nullptr || !path->is_string() || !is_safe_relative_path(path->as_string()) ||
            size == nullptr || !size->is_number() || size->as_double() < 0.0 ||
            !std::isfinite(size->as_double()) ||
            std::trunc(size->as_double()) != size->as_double() || hash == nullptr ||
            !hash->is_string() || hash->as_string().size() != 64U) {
            return make_error(ErrorCode::InvalidArgument, "malformed template archive entry");
        }
        out.archives.push_back({.relative_path = path->as_string(),
                                .size_bytes = static_cast<std::uint64_t>(size->as_double()),
                                .sha256 = hash->as_string()});
    }

    if (!read_string_array(doc.find("include_dirs"), out.include_dirs) ||
        !read_string_array(doc.find("compile_definitions"), out.compile_definitions) ||
        !read_string_array(doc.find("link_flags"), out.link_flags)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid include_dirs, compile_definitions, or link_flags array");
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

    std::vector<std::string> sorted_paths = archive_relative_paths;
    std::ranges::sort(sorted_paths);
    sorted_paths.erase(std::unique(sorted_paths.begin(), sorted_paths.end()), sorted_paths.end());

    for (const std::string& rel : sorted_paths) {
        if (!is_safe_relative_path(rel)) {
            return make_error(ErrorCode::InvalidArgument, "unsafe template archive path: " + rel);
        }
        const fs::path full = template_dir / rel;
        auto bytes = platform::read_file(full.string());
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
    if (auto wrote =
            atomic_write_text(template_dir / std::string(kTemplateManifestFile), serialized);
        !wrote) {
        return wrote.error();
    }
    return manifest;
}

Result<ExportTemplateManifest> validate_export_template(const fs::path& template_dir) {
    const fs::path manifest_path = template_dir / std::string(kTemplateManifestFile);
    auto text = platform::read_file(manifest_path.string());
    if (!text) {
        return make_error(ErrorCode::NotFound,
                          "template manifest not found: " + manifest_path.string());
    }
    auto parsed_json = json::parse(text.value());
    if (!parsed_json) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid template manifest JSON: " + parsed_json.error().message);
    }
    auto manifest = parse_template_manifest(parsed_json.value());
    if (!manifest) {
        return manifest.error();
    }
    for (const TemplateArchiveEntry& entry : manifest.value().archives) {
        const fs::path full = template_dir / entry.relative_path;
        auto bytes = platform::read_file(full.string());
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
    if (!fs::exists(cache_root, ec) || !fs::is_directory(cache_root, ec)) {
        return out;
    }
    std::vector<fs::path> candidates;
    if (fs::exists(cache_root / std::string(kTemplateManifestFile), ec)) {
        candidates.push_back(cache_root);
    }
    for (const auto& entry : fs::directory_iterator(cache_root, ec)) {
        if (entry.is_directory(ec) &&
            fs::exists(entry.path() / std::string(kTemplateManifestFile), ec)) {
            candidates.push_back(entry.path());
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
    for (InstalledTemplate& tpl : list_export_templates(cache_root)) {
        if (!tpl.valid) {
            continue;
        }
        if (tpl.manifest.target_triple != target_triple || tpl.manifest.config != config ||
            tpl.manifest.engine_version != engine_version) {
            continue;
        }
        if (!abi_hash.empty() && tpl.manifest.abi_hash != abi_hash) {
            continue;
        }
        return std::move(tpl);
    }
    return std::nullopt;
}

}
