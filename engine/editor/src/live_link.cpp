#include "slash/editor/live_link.hpp"

#include "slash/core/sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <optional>
#include <utility>

namespace slash::editor {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] float snap_value(float v, float step) noexcept {
    if (!std::isfinite(v)) {
        return 0.0F;
    }
    if (!std::isfinite(step) || step <= 1.0e-5F) {
        return v;
    }
    const double snapped =
        std::round(static_cast<double>(v) / static_cast<double>(step)) * static_cast<double>(step);
    if (!std::isfinite(snapped)) {
        return v;
    }
    return static_cast<float>(snapped);
}

[[nodiscard]] std::string_view format_name(LiveLinkFormat fmt) noexcept {
    switch (fmt) {
    case LiveLinkFormat::Usd:
        return "usd";
    case LiveLinkFormat::Alembic:
        return "alembic";
    case LiveLinkFormat::MaterialX:
        return "materialx";
    case LiveLinkFormat::Gltf:
        return "gltf";
    }
    return "usd";
}

[[nodiscard]] std::optional<std::string> hash_regular_file(const fs::path& path) {
    std::error_code ec;
    const fs::file_status st = fs::status(path, ec);
    if (ec || !fs::is_regular_file(st)) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return std::nullopt;
    }
    Sha256 hasher;
    std::array<char, 16384> buf{};
    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            hasher.update(std::string_view(buf.data(), static_cast<std::size_t>(got)));
        }
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return hasher.hex();
}

}

void ViewportGizmo::set_snap(float translate_snap, float rotate_snap_deg,
                             float scale_snap) noexcept {
    translate_snap_ =
        (std::isfinite(translate_snap) && translate_snap > 0.0F) ? translate_snap : 0.0F;
    rotate_snap_deg_ =
        (std::isfinite(rotate_snap_deg) && rotate_snap_deg > 0.0F) ? rotate_snap_deg : 0.0F;
    scale_snap_ = (std::isfinite(scale_snap) && scale_snap > 0.0F) ? scale_snap : 0.0F;
}

void ViewportGizmo::begin_drag(GizmoAxis axis, const GizmoTransform& initial,
                               float start_scalar) noexcept {
    axis_ = axis;
    initial_ = initial;
    start_scalar_ = std::isfinite(start_scalar) ? start_scalar : 0.0F;
    dragging_ = axis != GizmoAxis::None;
}

GizmoTransform ViewportGizmo::update_drag(float current_scalar) noexcept {
    if (!dragging_ || !std::isfinite(current_scalar)) {
        return initial_;
    }
    const float raw_delta = current_scalar - start_scalar_;
    if (!std::isfinite(raw_delta)) {
        return initial_;
    }
    GizmoTransform out = initial_;

    if (mode_ == GizmoMode::Translate) {
        const float d = snap_value(raw_delta, translate_snap_);
        if (axis_ == GizmoAxis::X || axis_ == GizmoAxis::Uniform) {
            out.position.x += d;
        }
        if (axis_ == GizmoAxis::Y || axis_ == GizmoAxis::Uniform) {
            out.position.y += d;
        }
        if (axis_ == GizmoAxis::Z || axis_ == GizmoAxis::Uniform) {
            out.position.z += d;
        }
    } else if (mode_ == GizmoMode::Rotate) {
        const float d = snap_value(raw_delta, rotate_snap_deg_);
        if (axis_ == GizmoAxis::X) {
            out.rotation_deg.x += d;
        } else if (axis_ == GizmoAxis::Y) {
            out.rotation_deg.y += d;
        } else if (axis_ == GizmoAxis::Z) {
            out.rotation_deg.z += d;
        }
    } else {
        const float d = snap_value(raw_delta, scale_snap_);
        if (d == 0.0F) {
            return out;
        }
        const real_t min_scale = 0.01F;
        const real_t delta_r = d;
        if (axis_ == GizmoAxis::X || axis_ == GizmoAxis::Uniform) {
            out.scale.x = std::max(min_scale, out.scale.x + delta_r);
        }
        if (axis_ == GizmoAxis::Y || axis_ == GizmoAxis::Uniform) {
            out.scale.y = std::max(min_scale, out.scale.y + delta_r);
        }
        if (axis_ == GizmoAxis::Z || axis_ == GizmoAxis::Uniform) {
            out.scale.z = std::max(min_scale, out.scale.z + delta_r);
        }
    }
    return out;
}

void ViewportGizmo::end_drag() noexcept {
    dragging_ = false;
    axis_ = GizmoAxis::None;
}

void DccLiveLinkSession::register_asset(const std::string& entity_id,
                                        std::filesystem::path source_path, LiveLinkFormat format) {
    if (entity_id.empty()) {
        return;
    }
    std::string preserved_hash;
    if (const auto it = watched_.find(entity_id); it != watched_.end() &&
                                                  it->second.source_path == source_path &&
                                                  it->second.format == format) {
        preserved_hash = it->second.last_sha256;
    }
    watched_[entity_id] = LiveLinkWatchEntry{.entity_id = entity_id,
                                             .source_path = std::move(source_path),
                                             .format = format,
                                             .last_sha256 = std::move(preserved_hash)};
}

bool DccLiveLinkSession::unregister_asset(std::string_view entity_id) {
    return watched_.erase(std::string(entity_id)) > 0U;
}

std::vector<LiveLinkDelta> DccLiveLinkSession::poll_changes() {
    std::vector<LiveLinkDelta> deltas;
    std::vector<std::string> keys;
    keys.reserve(watched_.size());
    for (const auto& [k, v] : watched_) {
        (void)v;
        keys.push_back(k);
    }
    std::sort(keys.begin(), keys.end());

    for (const std::string& key : keys) {
        LiveLinkWatchEntry& entry = watched_[key];
        const auto hash = hash_regular_file(entry.source_path);
        if (!hash.has_value()) {
            continue;
        }
        if (*hash != entry.last_sha256) {
            entry.last_sha256 = *hash;
            ++revision_;
            deltas.push_back({.revision = revision_,
                              .entity_id = entry.entity_id,
                              .format = entry.format,
                              .source_path = entry.source_path,
                              .content_sha256 = *hash});
        }
    }
    return deltas;
}

void DccLiveLinkSession::apply_delta_to_scene(json::Value& scene_doc, const LiveLinkDelta& delta) {
    if (!scene_doc.is_object() || delta.entity_id.empty()) {
        return;
    }
    if (scene_doc.find("entities") == nullptr || !scene_doc["entities"].is_object()) {
        scene_doc["entities"] = json::Object{};
    }
    json::Value& entities = scene_doc["entities"];
    if (entities.find(delta.entity_id) == nullptr || !entities[delta.entity_id].is_object()) {
        entities[delta.entity_id] = json::Object{};
    }
    json::Value& actor = entities[delta.entity_id];
    json::Value link = json::Object{};
    link["format"] = std::string(format_name(delta.format));
    link["source"] = delta.source_path.generic_string();
    link["sha256"] = delta.content_sha256;
    link["revision"] = static_cast<std::int64_t>(delta.revision);
    actor["live_link"] = std::move(link);
}

}
