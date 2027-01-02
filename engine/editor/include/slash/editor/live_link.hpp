#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace slash::editor {

enum class GizmoMode : std::uint8_t { Translate, Rotate, Scale };

enum class GizmoAxis : std::uint8_t { None, X, Y, Z, Uniform };

struct GizmoTransform {
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 rotation_deg{0.0F, 0.0F, 0.0F};
    Vec3 scale{1.0F, 1.0F, 1.0F};
};

class ViewportGizmo {
public:
    void set_mode(GizmoMode mode) noexcept { mode_ = mode; }
    [[nodiscard]] GizmoMode mode() const noexcept { return mode_; }
    void set_snap(float translate_snap, float rotate_snap_deg, float scale_snap) noexcept;

    void begin_drag(GizmoAxis axis, const GizmoTransform& initial, float start_scalar) noexcept;
    [[nodiscard]] GizmoTransform update_drag(float current_scalar) noexcept;
    void end_drag() noexcept;
    [[nodiscard]] bool dragging() const noexcept { return dragging_; }

private:
    GizmoMode mode_ = GizmoMode::Translate;
    GizmoAxis axis_ = GizmoAxis::None;
    GizmoTransform initial_;
    float start_scalar_ = 0.0F;
    float translate_snap_ = 0.0F;
    float rotate_snap_deg_ = 0.0F;
    float scale_snap_ = 0.0F;
    bool dragging_ = false;
};

enum class LiveLinkFormat : std::uint8_t { Usd, Alembic, MaterialX, Gltf };

struct LiveLinkWatchEntry {
    std::string entity_id;
    std::filesystem::path source_path;
    LiveLinkFormat format = LiveLinkFormat::Usd;
    std::string last_sha256;
};

struct LiveLinkDelta {
    std::uint64_t revision = 0U;
    std::string entity_id;
    LiveLinkFormat format = LiveLinkFormat::Usd;
    std::filesystem::path source_path;
    std::string content_sha256;
};

class DccLiveLinkSession {
public:
    void register_asset(std::string entity_id, std::filesystem::path source_path,
                        LiveLinkFormat format);
    bool unregister_asset(std::string_view entity_id);
    [[nodiscard]] std::size_t watched_count() const noexcept { return watched_.size(); }

    [[nodiscard]] std::vector<LiveLinkDelta> poll_changes();

    static void apply_delta_to_scene(json::Value& scene_doc, const LiveLinkDelta& delta);

private:
    std::uint64_t revision_ = 0U;
    std::unordered_map<std::string, LiveLinkWatchEntry> watched_;
};

}
