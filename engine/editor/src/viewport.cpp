// The viewport's tools: picking, the selection's outlines, the move, rotate and scale handles,
// and the editor's own camera.
#include "slash/editor/editor.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>

namespace slash::editor {
namespace {

// An axis's tip is this far from the handles' middle, in viewport pixels.
constexpr float kHandleLength = 72.0F;
// A handle's square, the dots along an axis and the rotate tool's ring.
constexpr float kHandleSize = 11.0F;
constexpr float kDotSize = 3.0F;
constexpr int kDots = 6;
constexpr float kRingRadius = 56.0F;
// A press this near a handle grabs it.
constexpr float kGrab = 9.0F;
// How far the selection's outline is from what it drew.
constexpr float kOutlineMargin = 2.0F;
// With Ctrl (or Command) held, a drag moves in steps of this many 2D pixels or 3D meters, turns
// in 15 degrees and scales in tenths.
constexpr double kSnap2D = 8.0;
constexpr double kSnap3D = 0.5;
constexpr double kSnapAngle = std::numbers::pi / 12.0;
constexpr double kSnapScale = 0.1;
// The camera: radians per pixel dragged, the zoom per wheel step, and its limits.
constexpr double kOrbitSpeed = 0.01;
constexpr double kZoomStep = 1.1;
constexpr double kMinZoom = 0.01;
constexpr double kMaxZoom = 100.0;
constexpr double kMaxPitch = 1.55;

constexpr Vec4 kOutlineColor{1.0F, 0.62F, 0.2F, 1.0F};
constexpr Vec4 kGrabbedColor{1.0F, 0.9F, 0.3F, 1.0F};

Vec2 v2(double x, double y) {
    return {static_cast<real_t>(x), static_cast<real_t>(y)};
}
Vec3 v3(double x, double y, double z) {
    return {static_cast<real_t>(x), static_cast<real_t>(y), static_cast<real_t>(z)};
}
double dot(Vec2 a, Vec2 b) {
    return (static_cast<double>(a.x) * b.x) + (static_cast<double>(a.y) * b.y);
}
double dot(Vec3 a, Vec3 b) {
    return (static_cast<double>(a.x) * b.x) + (static_cast<double>(a.y) * b.y) +
           (static_cast<double>(a.z) * b.z);
}
double length(Vec2 v) {
    return std::sqrt(dot(v, v));
}
double length(Vec3 v) {
    return std::sqrt(dot(v, v));
}
Vec2 unit(Vec2 v) {
    const double l = length(v);
    return l > 1.0e-9 ? v2(v.x / l, v.y / l) : Vec2{};
}
Vec3 unit(Vec3 v) {
    const double l = length(v);
    return l > 1.0e-9 ? v3(v.x / l, v.y / l, v.z / l) : Vec3{};
}
double snapped(double value, double step) {
    return std::round(value / step) * step;
}

json::Value to_json(Vec2 v) {
    return json::Array{static_cast<double>(v.x), static_cast<double>(v.y)};
}
json::Value to_json(Vec3 v) {
    return json::Array{static_cast<double>(v.x), static_cast<double>(v.y),
                       static_cast<double>(v.z)};
}
json::Value to_json(Vec4 c) {
    return json::Array{c.x, c.y, c.z, c.w};
}

// The rotation by angle radians round a unit axis.
world::Affine3D axis_rotation(Vec3 axis, double angle) {
    const double s = std::sin(angle / 2.0);
    return world::rotation_basis(Quat{.x = static_cast<real_t>(axis.x * s),
                                      .y = static_cast<real_t>(axis.y * s),
                                      .z = static_cast<real_t>(axis.z * s),
                                      .w = static_cast<real_t>(std::cos(angle / 2.0))});
}

// Where the orbit camera is, looking at its target.
world::Affine3D orbit_eye(const EditorCamera& camera) {
    const double yaw = camera.yaw;
    const double pitch = camera.pitch;
    const Vec3 back =
        v3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch));
    world::Affine3D eye = world::looking_at(back * -1.0F);
    eye.origin = camera.target + (back * camera.distance);
    return eye;
}

// The game's current Camera3D, for the editor camera's lens; the defaults without one.
world::Camera3D lens(const world::World& game) {
    const world::Tree3D tree(game);
    const entt::entity current = world::current_camera(game, tree);
    world::Camera3D camera =
        current != entt::null ? game.ecs().get<world::Camera3D>(current) : world::Camera3D{};
    camera.h_offset = 0.0F;
    camera.v_offset = 0.0F;
    return camera;
}

Vec4 axis_color(Editor::Part part) {
    switch (part) {
    case Editor::Part::X:
        return {0.95F, 0.3F, 0.35F, 1.0F};
    case Editor::Part::Y:
        return {0.45F, 0.85F, 0.3F, 1.0F};
    case Editor::Part::Z:
        return {0.3F, 0.55F, 1.0F, 1.0F};
    default:
        return {0.92F, 0.93F, 0.96F, 1.0F};
    }
}

std::string_view part_id(Editor::Part part) {
    switch (part) {
    case Editor::Part::Center:
        return "gizmo_center";
    case Editor::Part::X:
        return "gizmo_x";
    case Editor::Part::Y:
        return "gizmo_y";
    case Editor::Part::Z:
        return "gizmo_z";
    case Editor::Part::Ring:
        return "gizmo_ring";
    default:
        return "";
    }
}

constexpr std::array<Editor::Part, 5> kParts{Editor::Part::Center, Editor::Part::X, Editor::Part::Y,
                                             Editor::Part::Z, Editor::Part::Ring};

} // namespace

std::string_view tool_name(Tool tool) {
    switch (tool) {
    case Tool::Move:
        return "move";
    case Tool::Rotate:
        return "rotate";
    case Tool::Scale:
        return "scale";
    default:
        return "select";
    }
}

std::optional<Tool> tool_from_name(std::string_view name) {
    for (const Tool tool : {Tool::Select, Tool::Move, Tool::Rotate, Tool::Scale}) {
        if (tool_name(tool) == name) {
            return tool;
        }
    }
    return std::nullopt;
}

void Editor::set_tool(Tool tool) {
    // A drag belongs to the tool it began with.
    if (tool != tool_) {
        end_drag(false);
    }
    tool_ = tool;
    place_handles();
    sync_overlay();
}

// ---- The camera ----

void Editor::wake_camera() {
    if (camera_.active) {
        return;
    }
    // From where the game's cameras showed the last frame.
    const double zoom = length(frame_canvas_.x);
    camera_.zoom = static_cast<float>(zoom > 1.0e-6 ? zoom : 1.0);
    camera_.center = frame_canvas_.inverse().apply(viewport_.size * 0.5F);
    if (frame_view3d_) {
        const world::Affine3D& eye = frame_view3d_->eye;
        const Vec3 back = unit(eye.z);
        camera_.pitch = static_cast<float>(std::asin(std::clamp<double>(back.y, -1.0, 1.0)));
        camera_.yaw = static_cast<float>(
            std::atan2(static_cast<double>(back.x), static_cast<double>(back.z)));
        camera_.target = eye.origin - (back * camera_.distance);
    } else {
        camera_.yaw = 0.6F;
        camera_.pitch = 0.45F;
    }
    camera_.active = true;
}

void Editor::set_camera(const EditorCamera& camera) {
    camera_ = camera;
    camera_.active = true;
    camera_.zoom = static_cast<float>(std::clamp<double>(camera_.zoom, kMinZoom, kMaxZoom));
    camera_.pitch = static_cast<float>(std::clamp<double>(camera_.pitch, -kMaxPitch, kMaxPitch));
    camera_.distance = std::max(camera_.distance, 0.05F);
}

void Editor::reset_camera() {
    camera_ = EditorCamera{};
}

Result<void> Editor::focus(std::string_view id) {
    const world::World& game = session_->world();
    const entt::entity entity = game.find(id);
    if (entity == entt::null) {
        return make_error(ErrorCode::NotFound, "no entity has the id \"" + std::string(id) + "\"");
    }
    wake_camera();
    if (game.ecs().all_of<world::Transform2D>(entity)) {
        camera_.center = world::Tree2D(game).global(entity).position;
    }
    if (game.ecs().all_of<world::Transform3D>(entity)) {
        camera_.target = world::Tree3D(game).global(entity).origin;
    }
    return {};
}

std::optional<world::Affine2D> Editor::view2d() const {
    if (mode_ != Mode::Edit || !camera_.active) {
        return std::nullopt;
    }
    const real_t zoom = camera_.zoom;
    world::Affine2D view;
    view.x = {zoom, 0.0F};
    view.y = {0.0F, zoom};
    view.origin = (viewport_.size * 0.5F) - (camera_.center * zoom);
    return view;
}

std::optional<scene3d::CameraView> Editor::view3d() const {
    if (mode_ != Mode::Edit || !camera_.active || viewport_.size.y <= 0.0F) {
        return std::nullopt;
    }
    return scene3d::camera_view(lens(session_->world()), orbit_eye(camera_),
                                to_float(viewport_.size.x) / to_float(viewport_.size.y));
}

void Editor::zoom_at(Vec2 point, float steps) {
    wake_camera();
    const Vec2 local = point - viewport_.position;
    const Vec2 middle = viewport_.size * 0.5F;
    const double zoom = camera_.zoom;
    // The 2D world's point under the mouse stays under it.
    const Vec2 under = camera_.center + ((local - middle) * static_cast<real_t>(1.0 / zoom));
    const double zoomed = std::clamp(zoom * std::pow(kZoomStep, steps), kMinZoom, kMaxZoom);
    camera_.zoom = static_cast<float>(zoomed);
    camera_.center = under - ((local - middle) * static_cast<real_t>(1.0 / zoomed));
    camera_.distance =
        static_cast<float>(std::clamp(camera_.distance / std::pow(kZoomStep, steps), 0.05, 1.0e5));
}

// ---- What the frame drew ----

void Editor::frame_drawn(const canvas::FrameContents& contents, asset::Assets& assets) {
    const world::World& game = session_->world();
    drawn_ = true;
    if (!camera_.active || mode_ != Mode::Edit) {
        frame_canvas_ = contents.camera.canvas;
    }
    // The 3D shapes again after an edit, while dragging, and every few ticks while playing.
    const std::uint64_t revision = session_->revision();
    const bool moved = revision != placed_revision_ || drag_.kind == Drag::Kind::Handle ||
                       std::exchange(shapes_stale_, false) ||
                       (mode_ == Mode::Play && session_->playing() && game.tick() % 15 == 0);
    placed_revision_ = revision;
    placement_.update(game, assets, contents, viewport_.size, moved, view3d(), view2d());
    if (!camera_.active || mode_ != Mode::Edit) {
        frame_view3d_ = placement_.camera();
    }
    place_handles();
    sync_overlay();
}

Result<std::string> Editor::pick(Vec2 point) const {
    if (!drawn_) {
        return make_error(ErrorCode::InvalidArgument,
                          "the viewport hasn't drawn a frame yet: picking needs the editor's "
                          "window, not Headless Mode");
    }
    const entt::entity entity = placement_.pick(point);
    if (entity == entt::null) {
        return std::string();
    }
    return std::string(session_->world().id_of(entity));
}

std::vector<debug::ScreenRect> Editor::outlines() const {
    std::vector<debug::ScreenRect> out;
    if (!drawn_) {
        return out;
    }
    const world::World& game = session_->world();
    for (const std::string& id : selection_) {
        const entt::entity entity = game.find(id);
        if (entity == entt::null) {
            continue;
        }
        if (auto shown = placement_.rect(entity); shown && !shown->empty()) {
            out.push_back(*shown);
        }
    }
    return out;
}

void Editor::place_handles() {
    handles_.clear();
    if (tool_ == Tool::Select || mode_ != Mode::Edit || selection_.empty() || !drawn_) {
        return;
    }
    const world::World& game = session_->world();
    const entt::entity entity = game.find(selection_.front());
    if (entity == entt::null) {
        return;
    }
    const auto add_axes = [&](Vec2 center, const std::array<Vec3, 3>& axes, int count,
                              const auto& on_screen, double step) {
        for (int i = 0; i < count; ++i) {
            const auto at =
                on_screen(axes[static_cast<std::size_t>(i)] * static_cast<real_t>(step));
            if (!at) {
                continue;
            }
            const Vec2 along = *at - center;
            const double pixels = length(along);
            // An axis pointing at the camera has no way across the screen to drag along.
            if (pixels < 0.5) {
                continue;
            }
            const Vec2 direction = unit(along);
            handles_.push_back({.part = static_cast<Part>(static_cast<int>(Part::X) + i),
                                .at = center + (direction * kHandleLength),
                                .direction = direction,
                                .axis = axes[static_cast<std::size_t>(i)],
                                .units = static_cast<float>(pixels / step)});
        }
    };
    Vec2 center;
    if (game.ecs().all_of<world::Transform3D>(entity)) {
        const auto& camera = placement_.camera();
        if (!camera) {
            return;
        }
        const world::Affine3D global = world::Tree3D(game).global(entity);
        const auto middle = debug::project(*camera, global.origin, viewport_.size);
        if (!middle) {
            return;
        }
        center = middle->at;
        const std::array<Vec3, 3> axes =
            tool_ == Tool::Scale
                ? std::array<Vec3, 3>{unit(global.x), unit(global.y), unit(global.z)}
                : std::array<Vec3, 3>{Vec3{1.0F, 0.0F, 0.0F}, Vec3{0.0F, 1.0F, 0.0F},
                                      Vec3{0.0F, 0.0F, 1.0F}};
        const double step = std::max(0.001, 0.1 * middle->depth);
        add_axes(
            center, axes, 3,
            [&](Vec3 offset) -> std::optional<Vec2> {
                const auto at = debug::project(*camera, global.origin + offset, viewport_.size);
                return at ? std::optional<Vec2>(at->at) : std::nullopt;
            },
            step);
    } else if (game.ecs().all_of<world::Transform2D>(entity)) {
        const world::Tree2D tree(game);
        const world::Affine2D global = tree.global_affine(entity);
        const std::optional<world::Affine2D> view = view2d();
        const auto on_screen = [&](Vec2 point) {
            return view ? view->apply(point) : canvas::to_screen(game, point, entity);
        };
        center = on_screen(global.origin);
        const Vec2 x = tool_ == Tool::Scale ? unit(global.x) : Vec2{1.0F, 0.0F};
        const Vec2 y = tool_ == Tool::Scale ? unit(global.y) : Vec2{0.0F, 1.0F};
        add_axes(
            center, {Vec3{x.x, x.y, 0.0F}, Vec3{y.x, y.y, 0.0F}, Vec3{}}, 2,
            [&](Vec3 offset) -> std::optional<Vec2> {
                return on_screen(global.origin + Vec2{offset.x, offset.y});
            },
            1.0);
    } else {
        return;
    }
    if (tool_ == Tool::Rotate) {
        // 2D turns by the ring alone; 3D round the axis grabbed, or the view's by the ring.
        if (!game.ecs().all_of<world::Transform3D>(entity)) {
            handles_.clear();
        }
        handles_.push_back(
            {.part = Part::Ring, .at = center, .direction = {}, .axis = {}, .units = 0.0F});
    } else {
        handles_.push_back(
            {.part = Part::Center, .at = center, .direction = {}, .axis = {}, .units = 0.0F});
    }
}

void Editor::sync_overlay() {
    auto& ecs = world_.ecs();
    const auto place = [&](entt::entity entity, Vec2 at, float size) -> world::Widget& {
        auto& widget = ecs.get<world::Widget>(entity);
        const float x = to_float(at.x) - (size / 2.0F);
        const float y = to_float(at.y) - (size / 2.0F);
        widget.visible = true;
        widget.offset_left = x;
        widget.offset_top = y;
        widget.offset_right = x + size;
        widget.offset_bottom = y + size;
        return widget;
    };
    const auto filled = [](Vec4 color, float radius) {
        json::Value style;
        style["background_color"] = to_json(color);
        style["corner_radius"] = static_cast<std::int64_t>(std::lround(radius));
        return style;
    };

    // The handles, made the first time, and the selection's outlines, made as more are needed.
    bool grew = false;
    if (world_.find(part_id(Part::Center)) == entt::null) {
        json::Value components;
        components["Widget"]["pointer_mode"] = "ignore";
        components["Widget"]["visible"] = false;
        components["Panel"] = json::Object{};
        for (const Part part : kParts) {
            const std::string id(part_id(part));
            (void)make(id, components);
            for (int k = 0; k < kDots && part != Part::Center && part != Part::Ring; ++k) {
                (void)make(id + "_dot_" + std::to_string(k), components);
            }
        }
        grew = true;
    }
    const std::vector<debug::ScreenRect> shown =
        mode_ == Mode::Edit ? outlines() : std::vector<debug::ScreenRect>{};
    while (overlay_shown_ < shown.size()) {
        json::Value style;
        style["fill_center"] = false;
        style["border_width"] = 2;
        style["border_color"] = to_json(kOutlineColor);
        json::Value components;
        components["Widget"]["pointer_mode"] = "ignore";
        components["Widget"]["theme_styles"]["panel"] = std::move(style);
        components["Panel"] = json::Object{};
        (void)make("outline_" + std::to_string(overlay_shown_), components);
        ++overlay_shown_;
        grew = true;
    }
    if (grew) {
        std::vector<entt::entity> children{world_.find("viewport_picture")};
        for (std::size_t i = 0; i < overlay_shown_; ++i) {
            children.push_back(world_.find("outline_" + std::to_string(i)));
        }
        for (const Part part : kParts) {
            const std::string id(part_id(part));
            for (int k = 0; k < kDots && part != Part::Center && part != Part::Ring; ++k) {
                children.push_back(world_.find(id + "_dot_" + std::to_string(k)));
            }
        }
        for (const Part part : kParts) {
            children.push_back(world_.find(part_id(part)));
        }
        set_children(world_.find("viewport"), children);
    }
    for (std::size_t i = 0; i < overlay_shown_; ++i) {
        auto& widget = ecs.get<world::Widget>(world_.find("outline_" + std::to_string(i)));
        widget.visible = i < shown.size();
        if (widget.visible) {
            const debug::ScreenRect& rect = shown[i];
            widget.offset_left = rect.min_x - kOutlineMargin;
            widget.offset_top = rect.min_y - kOutlineMargin;
            widget.offset_right = rect.max_x + kOutlineMargin;
            widget.offset_bottom = rect.max_y + kOutlineMargin;
        }
    }

    // The tool's handles, and dots along each axis to its tip.
    for (const Part part : kParts) {
        const std::string id(part_id(part));
        const auto handle = std::find_if(handles_.begin(), handles_.end(),
                                         [&](const Handle& h) { return h.part == part; });
        const bool grabbed = drag_.kind == Drag::Kind::Handle && drag_.handle.part == part;
        const Vec4 color = grabbed ? kGrabbedColor : axis_color(part);
        const entt::entity entity = world_.find(id);
        if (handle == handles_.end()) {
            ecs.get<world::Widget>(entity).visible = false;
        } else if (part == Part::Ring) {
            world::Widget& ring = place(entity, handle->at, kRingRadius * 2.0F);
            json::Value style;
            style["fill_center"] = false;
            style["border_width"] = 3;
            style["border_color"] = to_json(color);
            style["corner_radius"] = static_cast<std::int64_t>(kRingRadius);
            ring.theme_styles["panel"] = std::move(style);
        } else {
            const bool square = tool_ == Tool::Scale || part == Part::Center;
            place(entity, handle->at, kHandleSize).theme_styles["panel"] =
                filled(color, square ? 1.0F : kHandleSize / 2.0F);
        }
        if (part == Part::Center || part == Part::Ring) {
            continue;
        }
        const auto center = std::find_if(handles_.begin(), handles_.end(), [](const Handle& h) {
            return h.part == Part::Center || h.part == Part::Ring;
        });
        for (int k = 0; k < kDots; ++k) {
            const entt::entity dot = world_.find(id + "_dot_" + std::to_string(k));
            if (handle == handles_.end() || center == handles_.end()) {
                ecs.get<world::Widget>(dot).visible = false;
                continue;
            }
            const real_t along = static_cast<real_t>(k + 1) / static_cast<real_t>(kDots + 1);
            place(dot, center->at + ((handle->at - center->at) * along), kDotSize)
                .theme_styles["panel"] = filled(color, 0.0F);
        }
    }
}

// ---- Dragging in the viewport ----

bool Editor::handle_viewport(const input::Event& event) {
    using input::EventType;
    using input::MouseButton;
    if (mode_ != Mode::Edit) {
        return false;
    }
    if (event.type == EventType::MouseMotion) {
        if (drag_.kind == Drag::Kind::None) {
            return false;
        }
        drag_to(event.position, input::is_key_pressed(world_, input::Key::Ctrl) ||
                                    input::is_key_pressed(world_, input::Key::Meta));
        return true;
    }
    if (event.type != EventType::MouseButton) {
        return false;
    }
    if (!event.pressed) {
        if (drag_.kind != Drag::Kind::None) {
            end_drag(true);
            return true;
        }
        return false;
    }
    if (!viewport_.contains(event.position) || drag_.kind != Drag::Kind::None) {
        return false;
    }
    const auto start_camera = [&](Drag::Kind kind) {
        wake_camera();
        drag_ = Drag{};
        drag_.kind = kind;
        drag_.start = event.position;
        drag_.camera = camera_;
    };
    const float steps = event.factor > 0.0F ? event.factor : 1.0F;
    switch (event.button) {
    case MouseButton::WheelUp:
        zoom_at(event.position, steps);
        break;
    case MouseButton::WheelDown:
        zoom_at(event.position, -steps);
        break;
    case MouseButton::Middle:
        start_camera(event.modifiers.shift ? Drag::Kind::Pan : Drag::Kind::Orbit);
        break;
    case MouseButton::Right:
        start_camera(Drag::Kind::Pan);
        break;
    case MouseButton::Left:
        if (event.modifiers.alt) {
            start_camera(Drag::Kind::Orbit);
        } else {
            press_viewport(event);
        }
        break;
    default:
        return false;
    }
    return true;
}

void Editor::press_viewport(const input::Event& event) {
    const Vec2 local = event.position - viewport_.position;
    // An asset picked in the library goes where the click is.
    if (!armed_asset_.empty()) {
        const std::string id = armed_asset_;
        arm_asset({});
        if (auto placed = place_asset(id, local); !placed) {
            note(placed.error().message, true);
        }
        return;
    }
    const auto start_handle = [&](const Handle& handle) {
        const world::World& game = session_->world();
        const entt::entity entity = game.find(selection_.front());
        drag_ = Drag{};
        drag_.kind = Drag::Kind::Handle;
        drag_.handle = handle;
        drag_.start = event.position;
        drag_.id = selection_.front();
        const auto middle = std::find_if(handles_.begin(), handles_.end(), [](const Handle& h) {
            return h.part == Part::Center || h.part == Part::Ring;
        });
        drag_.center = middle != handles_.end() ? middle->at : handle.at;
        drag_.is_3d = game.ecs().all_of<world::Transform3D>(entity);
        if (drag_.is_3d) {
            const world::Tree3D tree(game);
            drag_.start3d = game.ecs().get<world::Transform3D>(entity);
            const entt::entity parent = tree.transform_parent(entity);
            drag_.parent3d = parent != entt::null ? tree.global(parent) : world::Affine3D{};
            drag_.global3d = tree.global(entity);
        } else {
            const world::Tree2D tree(game);
            drag_.start2d = game.ecs().get<world::Transform2D>(entity);
            const entt::entity parent = tree.transform_parent(entity);
            drag_.parent2d = parent != entt::null ? tree.global_affine(parent) : world::Affine2D{};
        }
    };
    // A handle first: the axes' tips, then the middle and the ring.
    for (const bool middles : {false, true}) {
        for (const Handle& handle : handles_) {
            const bool middle = handle.part == Part::Center || handle.part == Part::Ring;
            if (middle != middles) {
                continue;
            }
            const double off = length(local - handle.at);
            const bool hit =
                handle.part == Part::Ring ? std::abs(off - kRingRadius) <= kGrab : off <= kGrab;
            if (hit) {
                start_handle(handle);
                sync_overlay();
                return;
            }
        }
    }
    // Else what is under the mouse: Shift adds it to the selection or takes it out; dragging the
    // selected entity with the move tool moves it.
    auto picked = pick(local);
    const std::string id = picked ? picked.value() : std::string();
    if (event.modifiers.shift) {
        if (id.empty()) {
            return;
        }
        std::vector<std::string> ids = selection_;
        if (const auto at = std::find(ids.begin(), ids.end(), id); at != ids.end()) {
            ids.erase(at);
        } else {
            ids.push_back(id);
        }
        (void)select(std::move(ids));
    } else if (id.empty()) {
        (void)select({});
    } else if (selection_.empty() || selection_.front() != id) {
        (void)select({id});
    }
    place_handles();
    if (tool_ == Tool::Move && !id.empty() && !event.modifiers.shift) {
        const auto middle = std::find_if(handles_.begin(), handles_.end(),
                                         [](const Handle& h) { return h.part == Part::Center; });
        if (middle != handles_.end()) {
            start_handle(*middle);
        }
    }
    sync_overlay();
}

void Editor::drag_to(Vec2 position, bool snap) {
    const Vec2 moved = position - drag_.start;
    if (drag_.kind == Drag::Kind::Orbit || drag_.kind == Drag::Kind::Pan) {
        const EditorCamera& from = drag_.camera;
        EditorCamera to = from;
        // The 2D view follows the mouse either way.
        to.center = from.center - (moved * static_cast<real_t>(1.0 / from.zoom));
        if (drag_.kind == Drag::Kind::Orbit) {
            to.yaw = static_cast<float>(from.yaw - (moved.x * kOrbitSpeed));
            to.pitch = static_cast<float>(
                std::clamp(from.pitch + (moved.y * kOrbitSpeed), -kMaxPitch, kMaxPitch));
        } else {
            const world::Affine3D eye = orbit_eye(from);
            const double fov = lens(session_->world()).fov * std::numbers::pi / 180.0;
            const double meters =
                from.distance * 2.0 * std::tan(fov / 2.0) / std::max<double>(viewport_.size.y, 1.0);
            to.target = from.target - (unit(eye.x) * static_cast<real_t>(moved.x * meters)) +
                        (unit(eye.y) * static_cast<real_t>(moved.y * meters));
        }
        camera_ = to;
        return;
    }
    if (drag_.kind != Drag::Kind::Handle) {
        return;
    }
    world::World& game = session_->world();
    const entt::entity entity = game.find(drag_.id);
    if (entity == entt::null || !(drag_.is_3d ? game.ecs().all_of<world::Transform3D>(entity)
                                              : game.ecs().all_of<world::Transform2D>(entity))) {
        drag_ = Drag{};
        return;
    }
    const Handle& handle = drag_.handle;
    const Vec2 cursor = position - viewport_.position;
    // Pixels along the handle's axis, and that in world units.
    const double along = dot(moved, handle.direction);
    const double units = handle.units > 0.0F ? along / handle.units : 0.0;
    switch (tool_) {
    case Tool::Move:
        if (drag_.is_3d) {
            Vec3 delta;
            if (handle.part == Part::Center) {
                // In the camera's plane, at the entity's depth.
                const auto& camera = placement_.camera();
                if (!camera) {
                    return;
                }
                const Vec3 origin = drag_.global3d.origin;
                const Vec3 right = unit(camera->eye.x);
                const Vec3 up = unit(camera->eye.y);
                const auto middle = debug::project(*camera, origin, viewport_.size);
                const double step = middle ? std::max(0.001, 0.1 * middle->depth) : 1.0;
                const auto r = debug::project(*camera, origin + (right * static_cast<real_t>(step)),
                                              viewport_.size);
                const auto u = debug::project(*camera, origin + (up * static_cast<real_t>(step)),
                                              viewport_.size);
                if (!middle || !r || !u) {
                    return;
                }
                const double per_right = length(r->at - middle->at) / step;
                const double per_up = length(u->at - middle->at) / step;
                delta = (right * static_cast<real_t>(moved.x / std::max(per_right, 1.0e-6))) -
                        (up * static_cast<real_t>(moved.y / std::max(per_up, 1.0e-6)));
            } else {
                delta = handle.axis * static_cast<real_t>(units);
            }
            if (snap) {
                delta = v3(snapped(delta.x, kSnap3D), snapped(delta.y, kSnap3D),
                           snapped(delta.z, kSnap3D));
            }
            const Vec3 global = drag_.global3d.origin + delta;
            game.ecs().get<world::Transform3D>(entity).position =
                drag_.parent3d.inverse().apply(global);
        } else {
            Vec2 delta;
            if (handle.part == Part::Center) {
                const world::Affine2D view = view2d().value_or(frame_canvas_).inverse();
                delta = view.apply(moved) - view.apply(Vec2{});
            } else {
                delta = Vec2{handle.axis.x, handle.axis.y} * static_cast<real_t>(units);
            }
            if (snap) {
                delta = v2(snapped(delta.x, kSnap2D), snapped(delta.y, kSnap2D));
            }
            const Vec2 global = drag_.parent2d.apply(drag_.start2d.position) + delta;
            game.ecs().get<world::Transform2D>(entity).position =
                drag_.parent2d.inverse().apply(global);
        }
        break;
    case Tool::Rotate: {
        const Vec2 from = (drag_.start - viewport_.position) - drag_.center;
        const Vec2 to = cursor - drag_.center;
        if (length(from) < 1.0 || length(to) < 1.0) {
            return;
        }
        // Clockwise on the screen is positive, as y points down.
        double angle = std::atan2(static_cast<double>(to.y), static_cast<double>(to.x)) -
                       std::atan2(static_cast<double>(from.y), static_cast<double>(from.x));
        angle = std::remainder(angle, 2.0 * std::numbers::pi);
        if (snap) {
            angle = snapped(angle, kSnapAngle);
        }
        if (!drag_.is_3d) {
            game.ecs().get<world::Transform2D>(entity).rotation =
                static_cast<float>(drag_.start2d.rotation + angle);
            break;
        }
        const auto& camera = placement_.camera();
        if (!camera) {
            return;
        }
        const Vec3 forward = unit(camera->eye.z) * -1.0F;
        const Vec3 axis = handle.part == Part::Ring ? forward * -1.0F : handle.axis;
        // An axis toward the viewer turns counterclockwise on the screen as its angle grows.
        const double turn = dot(axis, forward) < 0.0 ? -angle : angle;
        const Vec3 local = unit(drag_.parent3d.inverse().basis(axis));
        const world::Affine3D turned =
            axis_rotation(local, turn) *
            world::rotation_basis(world::quaternion(drag_.start3d.rotation));
        game.ecs().get<world::Transform3D>(entity).rotation =
            world::euler(world::orthonormalized(turned));
        break;
    }
    case Tool::Scale: {
        double factor = handle.part == Part::Center
                            ? 1.0 + ((moved.x - moved.y) / (2.0 * kHandleLength))
                            : 1.0 + (along / kHandleLength);
        if (snap) {
            factor = snapped(factor, kSnapScale);
        }
        factor = std::max(factor, 0.01);
        const auto scaled = [&](Part part, real_t value) {
            return handle.part == Part::Center || handle.part == part
                       ? static_cast<real_t>(value * factor)
                       : value;
        };
        if (drag_.is_3d) {
            const Vec3 start = drag_.start3d.scale;
            game.ecs().get<world::Transform3D>(entity).scale = {
                scaled(Part::X, start.x), scaled(Part::Y, start.y), scaled(Part::Z, start.z)};
        } else {
            const Vec2 start = drag_.start2d.scale;
            game.ecs().get<world::Transform2D>(entity).scale = {scaled(Part::X, start.x),
                                                                scaled(Part::Y, start.y)};
        }
        break;
    }
    case Tool::Select:
        break;
    }
}

void Editor::end_drag(bool keep) {
    const Drag drag = std::exchange(drag_, Drag{});
    if (drag.kind != Drag::Kind::Handle) {
        return;
    }
    // The 3D shapes are read again where the entity ends up, also when it goes back.
    shapes_stale_ = true;
    world::World& game = session_->world();
    const entt::entity entity = game.find(drag.id);
    if (entity == entt::null) {
        return;
    }
    // The world goes back as it was, and the session makes the change: one undoable edit.
    json::Value fields = json::Object{};
    if (drag.is_3d) {
        auto* now = game.ecs().try_get<world::Transform3D>(entity);
        if (now == nullptr) {
            return;
        }
        const world::Transform3D dragged = *now;
        now->position = drag.start3d.position;
        now->rotation = drag.start3d.rotation;
        now->scale = drag.start3d.scale;
        if (dragged.position != drag.start3d.position) {
            fields["position"] = to_json(dragged.position);
        }
        if (dragged.rotation != drag.start3d.rotation) {
            fields["rotation"] = to_json(dragged.rotation);
        }
        if (dragged.scale != drag.start3d.scale) {
            fields["scale"] = to_json(dragged.scale);
        }
    } else {
        auto* now = game.ecs().try_get<world::Transform2D>(entity);
        if (now == nullptr) {
            return;
        }
        const world::Transform2D dragged = *now;
        now->position = drag.start2d.position;
        now->rotation = drag.start2d.rotation;
        now->scale = drag.start2d.scale;
        if (dragged.position != drag.start2d.position) {
            fields["position"] = to_json(dragged.position);
        }
        if (dragged.rotation != drag.start2d.rotation) {
            fields["rotation"] = static_cast<double>(dragged.rotation);
        }
        if (dragged.scale != drag.start2d.scale) {
            fields["scale"] = to_json(dragged.scale);
        }
    }
    if (keep && fields.size() > 0) {
        json::Value params;
        params["id"] = drag.id;
        params["components"][drag.is_3d ? "Transform3D" : "Transform2D"] = std::move(fields);
        (void)run("component.set", params);
    }
    sync_overlay();
}

} // namespace slash::editor
