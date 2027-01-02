#include "slash/world/ofpa.hpp"

#include "slash/core/sha256.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

namespace slash::world {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] bool is_valid_sha256_hex(std::string_view hex) noexcept {
    if (hex.size() != 64U) {
        return false;
    }
    return std::ranges::all_of(
        hex, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] bool is_safe_rel_path(std::string_view rel) noexcept {
    if (rel.empty() || rel.front() == '/' || rel.find('\\') != std::string_view::npos ||
        rel.find('\0') != std::string_view::npos) {
        return false;
    }
    if (rel.size() >= 2U && rel[1] == ':') {
        return false;
    }
    std::size_t pos = 0U;
    while (pos < rel.size()) {
        const std::size_t slash = rel.find('/', pos);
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

[[nodiscard]] bool is_actor_rel_path(std::string_view rel) noexcept {
    if (!is_safe_rel_path(rel)) {
        return false;
    }
    if (rel.size() <= kOfpaActorsDir.size() + 1U) {
        return false;
    }
    if (!rel.starts_with(kOfpaActorsDir) || rel[kOfpaActorsDir.size()] != '/') {
        return false;
    }
    const std::string_view leaf = rel.substr(kOfpaActorsDir.size() + 1U);
    return !leaf.empty() && leaf.find('/') == std::string_view::npos;
}

[[nodiscard]] bool is_contained_without_symlinks(const fs::path& root, std::string_view rel) {
    if (!is_safe_rel_path(rel)) {
        return false;
    }
    fs::path current = root;
    std::size_t pos = 0U;
    while (pos < rel.size()) {
        const std::size_t slash = rel.find('/', pos);
        const std::size_t end = slash == std::string_view::npos ? rel.size() : slash;
        current /= rel.substr(pos, end - pos);
        std::error_code ec;
        const fs::file_status st = fs::symlink_status(current, ec);
        if (ec) {
            if (ec != std::errc::no_such_file_or_directory) {
                return false;
            }
        } else if (fs::is_symlink(st)) {
            return false;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1U;
    }
    return true;
}

[[nodiscard]] Result<std::string> read_text_file(const fs::path& path) {
    std::error_code ec;
    const fs::file_status lst = fs::symlink_status(path, ec);
    if (ec) {
        if (ec == std::errc::no_such_file_or_directory) {
            return make_error(ErrorCode::NotFound, "file not found: " + path.string());
        }
        return make_error(ErrorCode::PlatformFailure,
                          "failed inspecting file: " + path.string() + ": " + ec.message());
    }
    if (fs::is_symlink(lst) || !fs::is_regular_file(lst)) {
        return make_error(ErrorCode::InvalidArgument,
                          "refusing to read symlink or non-regular file: " + path.string());
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return make_error(ErrorCode::PlatformFailure, "could not open file: " + path.string());
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        return make_error(ErrorCode::PlatformFailure, "failed reading file: " + path.string());
    }
    return ss.str();
}

[[nodiscard]] Result<void> write_text_atomic(const fs::path& target, std::string_view content) {
    std::error_code ec;
    if (!target.parent_path().empty()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::PlatformFailure,
                              "could not create parent directory: " + ec.message());
        }
    }
    static std::atomic<std::uint64_t> seq{0U};
    const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto tid_hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
    fs::path tmp;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::uint64_t id = seq.fetch_add(1U, std::memory_order_relaxed);
        const std::string token =
            std::to_string(now_ns) + "." + std::to_string(tid_hash) + "." + std::to_string(id);
        fs::path candidate = target.string() + ".tmp." + token;
        std::error_code st_ec;
        const fs::file_status st = fs::symlink_status(candidate, st_ec);
        if (st_ec == std::errc::no_such_file_or_directory || (!st_ec && !fs::exists(st))) {
            tmp = std::move(candidate);
            break;
        }
    }
    if (tmp.empty()) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed allocating unique temp path for: " + target.string());
    }
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return make_error(ErrorCode::PlatformFailure,
                              "could not open temp file: " + tmp.string());
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            fs::remove(tmp, ec);
            return make_error(ErrorCode::PlatformFailure,
                              "failed writing temp file: " + tmp.string());
        }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return make_error(ErrorCode::PlatformFailure,
                          "failed renaming temp file into place: " + ec.message());
    }
    return {};
}

[[nodiscard]] Result<void> write_manifest(const fs::path& ofpa_dir, OfpaManifest manifest) {
    if (!is_contained_without_symlinks(ofpa_dir, kOfpaManifestFile)) {
        return make_error(ErrorCode::InvalidArgument, "OFPA manifest path is a symlink");
    }
    std::sort(
        manifest.actors.begin(), manifest.actors.end(),
        [](const OfpaActorEntry& a, const OfpaActorEntry& b) { return a.entity_id < b.entity_id; });

    json::Value doc = json::Object{};
    doc["format_version"] = static_cast<std::int64_t>(manifest.format_version);
    doc["header"] = manifest.header_fields;

    json::Array arr;
    arr.reserve(manifest.actors.size());
    for (const OfpaActorEntry& entry : manifest.actors) {
        json::Value item = json::Object{};
        item["id"] = entry.entity_id;
        item["path"] = entry.relative_path;
        item["sha256"] = entry.sha256;
        arr.push_back(std::move(item));
    }
    doc["actors"] = std::move(arr);

    const std::string text = json::write(doc, json::Style::Pretty) + "\n";
    return write_text_atomic(ofpa_dir / std::string(kOfpaManifestFile), text);
}

}

std::string ofpa_actor_filename(std::string_view entity_id) {
    const std::string hash = sha256_hex(entity_id).substr(0U, 12U);
    std::string safe;
    safe.reserve(std::min<std::size_t>(entity_id.size(), 32U));
    for (const char c : entity_id) {
        if (safe.size() >= 32U) {
            break;
        }
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '-' || c == '_';
        safe.push_back(alnum ? c : '_');
    }
    if (safe.empty()) {
        safe = "actor";
    }
    return safe + "_" + hash + ".actor.json";
}

Result<OfpaManifest> unpack_scene_to_ofpa(const json::Value& scene_doc, const fs::path& ofpa_dir) {
    if (!scene_doc.is_object()) {
        return make_error(ErrorCode::InvalidArgument, "scene document must be a JSON object");
    }
    std::error_code ec;
    fs::create_directories(ofpa_dir / std::string(kOfpaActorsDir), ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed creating OFPA directory: " + ec.message());
    }
    if (!is_contained_without_symlinks(ofpa_dir, kOfpaActorsDir) ||
        !is_contained_without_symlinks(ofpa_dir, kOfpaManifestFile)) {
        return make_error(ErrorCode::InvalidArgument, "OFPA root contains unsafe symlink");
    }

    OfpaManifest manifest;
    manifest.format_version = kOfpaFormatVersion;
    manifest.header_fields = json::Object{};
    for (const auto& [k, v] : scene_doc.as_object()) {
        if (k != "entities") {
            manifest.header_fields[k] = v;
        }
    }

    std::set<std::string> keep_files;
    if (const json::Value* entities = scene_doc.find("entities"); entities != nullptr) {
        if (!entities->is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "scene document 'entities' field must be an object");
        }
        for (const auto& [eid, actor_val] : entities->as_object()) {
            if (eid.empty()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "OFPA actor entity_id must not be empty");
            }
            const std::string filename = ofpa_actor_filename(eid);
            const std::string rel = std::string(kOfpaActorsDir) + "/" + filename;
            if (!is_actor_rel_path(rel) || !is_contained_without_symlinks(ofpa_dir, rel)) {
                return make_error(ErrorCode::InvalidArgument, "unsafe OFPA actor path: " + rel);
            }
            json::Value wrapper = json::Object{};
            wrapper["id"] = eid;
            wrapper["actor"] = actor_val;
            const std::string text = json::write(wrapper, json::Style::Pretty) + "\n";
            if (const auto wrote = write_text_atomic(ofpa_dir / rel, text); !wrote) {
                return wrote.error();
            }
            keep_files.insert(filename);
            manifest.actors.push_back(
                {.entity_id = eid, .relative_path = rel, .sha256 = sha256_hex(text)});
        }
    }

    std::sort(
        manifest.actors.begin(), manifest.actors.end(),
        [](const OfpaActorEntry& a, const OfpaActorEntry& b) { return a.entity_id < b.entity_id; });

    if (const auto wrote = write_manifest(ofpa_dir, manifest); !wrote) {
        return wrote.error();
    }

    const fs::path actors_dir = ofpa_dir / std::string(kOfpaActorsDir);
    std::error_code it_ec;
    for (const fs::directory_entry& de : fs::directory_iterator(actors_dir, it_ec)) {
        if (it_ec) {
            break;
        }
        const std::string fname = de.path().filename().string();
        if (fname.ends_with(".actor.json") && !keep_files.contains(fname)) {
            std::error_code rm_ec;
            fs::remove(de.path(), rm_ec);
        }
    }
    return manifest;
}

Result<OfpaManifest> read_ofpa_manifest(const fs::path& ofpa_dir) {
    if (!is_contained_without_symlinks(ofpa_dir, kOfpaManifestFile)) {
        return make_error(ErrorCode::InvalidArgument, "OFPA manifest path is unsafe or symlinked");
    }
    const fs::path manifest_path = ofpa_dir / std::string(kOfpaManifestFile);
    const auto text = read_text_file(manifest_path);
    if (!text) {
        return text.error();
    }
    const auto parsed = json::parse(text.value());
    if (!parsed || !parsed.value().is_object()) {
        return make_error(ErrorCode::InvalidArgument, "invalid OFPA manifest JSON");
    }
    const json::Value& doc = parsed.value();
    const json::Value* ver = doc.find("format_version");
    if (ver == nullptr || !ver->is_int() ||
        ver->as_int() != static_cast<std::int64_t>(kOfpaFormatVersion)) {
        return make_error(ErrorCode::InvalidArgument, "unsupported OFPA format_version");
    }

    OfpaManifest out;
    out.format_version = static_cast<std::uint32_t>(ver->as_int());
    if (const json::Value* hdr = doc.find("header"); hdr != nullptr) {
        if (!hdr->is_object()) {
            return make_error(ErrorCode::InvalidArgument, "OFPA manifest 'header' must be object");
        }
        out.header_fields = *hdr;
    }
    const json::Value* actors = doc.find("actors");
    if (actors == nullptr || !actors->is_array()) {
        return make_error(ErrorCode::InvalidArgument, "OFPA manifest missing 'actors' array");
    }

    std::set<std::string> seen_ids;
    std::set<std::string> seen_paths;
    for (const json::Value& item : actors->as_array()) {
        if (!item.is_object()) {
            return make_error(ErrorCode::InvalidArgument, "OFPA actor entry must be an object");
        }
        const json::Value* id = item.find("id");
        const json::Value* path = item.find("path");
        const json::Value* sha = item.find("sha256");
        if (id == nullptr || !id->is_string() || id->as_string().empty() || path == nullptr ||
            !path->is_string() || !is_actor_rel_path(path->as_string()) || sha == nullptr ||
            !sha->is_string() || !is_valid_sha256_hex(sha->as_string())) {
            return make_error(ErrorCode::InvalidArgument, "malformed OFPA actor manifest entry");
        }
        if (!seen_ids.insert(id->as_string()).second) {
            return make_error(ErrorCode::InvalidArgument,
                              "duplicate OFPA actor id: " + id->as_string());
        }
        if (!seen_paths.insert(path->as_string()).second) {
            return make_error(ErrorCode::InvalidArgument,
                              "duplicate OFPA actor path: " + path->as_string());
        }
        out.actors.push_back({.entity_id = id->as_string(),
                              .relative_path = path->as_string(),
                              .sha256 = sha->as_string()});
    }
    return out;
}

Result<json::Value> pack_ofpa_to_scene(const fs::path& ofpa_dir) {
    const auto manifest = read_ofpa_manifest(ofpa_dir);
    if (!manifest) {
        return manifest.error();
    }

    json::Value scene = json::Object{};
    if (manifest.value().header_fields.is_object()) {
        for (const auto& [k, v] : manifest.value().header_fields.as_object()) {
            scene[k] = v;
        }
    }

    json::Value entities = json::Object{};
    for (const OfpaActorEntry& entry : manifest.value().actors) {
        if (!is_actor_rel_path(entry.relative_path) ||
            !is_contained_without_symlinks(ofpa_dir, entry.relative_path)) {
            return make_error(ErrorCode::InvalidArgument,
                              "unsafe or symlinked OFPA actor path: " + entry.relative_path);
        }
        const auto actor_text = read_text_file(ofpa_dir / entry.relative_path);
        if (!actor_text) {
            return actor_text.error();
        }
        if (sha256_hex(actor_text.value()) != entry.sha256) {
            return make_error(ErrorCode::InvalidArgument,
                              "OFPA actor checksum mismatch for " + entry.entity_id);
        }
        const auto actor_json = json::parse(actor_text.value());
        if (!actor_json || !actor_json.value().is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid JSON in OFPA actor file: " + entry.relative_path);
        }
        const json::Value* file_id = actor_json.value().find("id");
        if (file_id == nullptr || !file_id->is_string() ||
            file_id->as_string() != entry.entity_id) {
            return make_error(ErrorCode::InvalidArgument,
                              "OFPA actor file id mismatch for " + entry.entity_id);
        }
        const json::Value* actor_payload = actor_json.value().find("actor");
        if (actor_payload == nullptr) {
            return make_error(ErrorCode::InvalidArgument,
                              "missing 'actor' payload in " + entry.relative_path);
        }
        entities[entry.entity_id] = *actor_payload;
    }
    scene["entities"] = std::move(entities);
    return scene;
}

Result<OfpaActorEntry> upsert_ofpa_actor(const fs::path& ofpa_dir, std::string_view entity_id,
                                         const json::Value& actor_doc) {
    if (entity_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "entity_id must not be empty");
    }
    auto manifest = read_ofpa_manifest(ofpa_dir);
    if (!manifest) {
        return manifest.error();
    }

    const std::string rel = std::string(kOfpaActorsDir) + "/" + ofpa_actor_filename(entity_id);
    if (!is_actor_rel_path(rel) || !is_contained_without_symlinks(ofpa_dir, rel)) {
        return make_error(ErrorCode::InvalidArgument, "unsafe OFPA actor path: " + rel);
    }

    json::Value wrapper = json::Object{};
    wrapper["id"] = std::string(entity_id);
    wrapper["actor"] = actor_doc;
    const std::string text = json::write(wrapper, json::Style::Pretty) + "\n";
    if (const auto wrote = write_text_atomic(ofpa_dir / rel, text); !wrote) {
        return wrote.error();
    }

    OfpaActorEntry updated{
        .entity_id = std::string(entity_id), .relative_path = rel, .sha256 = sha256_hex(text)};
    std::string old_rel;
    bool replaced = false;
    for (OfpaActorEntry& e : manifest.value().actors) {
        if (e.entity_id == entity_id) {
            if (e.relative_path != rel) {
                old_rel = e.relative_path;
            }
            e = updated;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        manifest.value().actors.push_back(updated);
    }
    if (const auto wrote = write_manifest(ofpa_dir, manifest.value()); !wrote) {
        return wrote.error();
    }
    if (!old_rel.empty() && is_actor_rel_path(old_rel) &&
        is_contained_without_symlinks(ofpa_dir, old_rel)) {
        std::error_code rm_ec;
        fs::remove(ofpa_dir / old_rel, rm_ec);
    }
    return updated;
}

Result<bool> remove_ofpa_actor(const fs::path& ofpa_dir, std::string_view entity_id) {
    auto manifest = read_ofpa_manifest(ofpa_dir);
    if (!manifest) {
        return manifest.error();
    }
    const auto it =
        std::find_if(manifest.value().actors.begin(), manifest.value().actors.end(),
                     [entity_id](const OfpaActorEntry& e) { return e.entity_id == entity_id; });
    if (it == manifest.value().actors.end()) {
        return false;
    }
    const std::string rel = it->relative_path;
    if (!is_actor_rel_path(rel) || !is_contained_without_symlinks(ofpa_dir, rel)) {
        return make_error(ErrorCode::InvalidArgument, "unsafe OFPA actor path: " + rel);
    }
    manifest.value().actors.erase(it);
    if (const auto wrote = write_manifest(ofpa_dir, manifest.value()); !wrote) {
        return wrote.error();
    }
    std::error_code ec;
    fs::remove(ofpa_dir / rel, ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed removing OFPA actor file: " + ec.message());
    }
    return true;
}

Result<OfpaDiff> diff_ofpa_directories(const fs::path& base_dir, const fs::path& current_dir) {
    const auto base = read_ofpa_manifest(base_dir);
    if (!base) {
        return base.error();
    }
    const auto cur = read_ofpa_manifest(current_dir);
    if (!cur) {
        return cur.error();
    }

    std::map<std::string, std::string> base_map;
    for (const OfpaActorEntry& e : base.value().actors) {
        base_map.emplace(e.entity_id, e.sha256);
    }
    std::map<std::string, std::string> cur_map;
    for (const OfpaActorEntry& e : cur.value().actors) {
        cur_map.emplace(e.entity_id, e.sha256);
    }

    OfpaDiff diff;
    for (const auto& [id, sha] : cur_map) {
        const auto bit = base_map.find(id);
        if (bit == base_map.end()) {
            diff.added.push_back(id);
        } else if (bit->second != sha) {
            diff.modified.push_back(id);
        }
    }
    for (const auto& [id, sha] : base_map) {
        (void)sha;
        if (!cur_map.contains(id)) {
            diff.removed.push_back(id);
        }
    }
    return diff;
}

}
