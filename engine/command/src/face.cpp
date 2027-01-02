#include "slash/command/face.hpp"

#include "face_brief.hpp"
#include "params.hpp"
#include "portrait.hpp"
#include "stage.hpp"
#include "values.hpp"

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_fit.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/shape_space.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/scene3d/surface_tree.hpp"
#include "slash/storyboard/storyboard.hpp"
#include "slash/world/character.hpp"
#include "slash/world/components.hpp"
#include "slash/world/face.hpp"
#include "slash/world/shapes.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

constexpr real_t kDefaultShape = 0.5F;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr std::string_view kRulesKind = "face_rules/";
constexpr std::size_t kLatitudes = 30;
constexpr std::size_t kLongitudes = 33;
constexpr float kLatitudeLow = -75.0F;
constexpr float kLatitudeSpan = 140.0F;
constexpr float kLongitudeLow = -80.0F;
constexpr float kLongitudeSpan = 160.0F;
constexpr std::size_t kProfileRows = 96;

world::FileReader reader_of(Session& session) {
    return [&session](std::string_view path) -> Result<std::string> {
        auto text = session.read_project_file(path);
        if (!text) {
            return text.error();
        }
        if (!text.value()) {
            return make_error(ErrorCode::NotFound, quoted(path) + " doesn't exist");
        }
        return std::move(*text.value());
    };
}

const json::Value* field(const json::Value& value, std::string_view name) {
    return value.is_object() ? value.find(name) : nullptr;
}

std::string text_of(const json::Value& value, std::string_view name) {
    const json::Value* found = field(value, name);
    return found != nullptr && found->is_string() ? found->as_string() : std::string();
}

Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

real_t dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

const std::vector<Vec3>& ray_directions() {
    static const std::vector<Vec3> directions = [] {
        std::vector<Vec3> out;
        for (std::size_t i = 0; i < kLatitudes; ++i) {
            const float lat = (kLatitudeLow + (kLatitudeSpan * static_cast<float>(i) /
                                               static_cast<float>(kLatitudes - 1))) *
                              (kPi / 180.0F);
            for (std::size_t j = 0; j < kLongitudes; ++j) {
                const float lon = (kLongitudeLow + (kLongitudeSpan * static_cast<float>(j) /
                                                    static_cast<float>(kLongitudes - 1))) *
                                  (kPi / 180.0F);
                const Vec2f up = cos_sin(lat);
                const Vec2f round = cos_sin(lon);
                out.push_back({up.x * round.y, up.y, up.x * round.x});
            }
        }
        return out;
    }();
    return directions;
}

struct Measures {
    bool standard = false;
    std::vector<real_t> depth;
    std::vector<real_t> profile;
    std::vector<double> region_sigmas;
};

struct Angles {
    float lon_low = 0.0F;
    float lon_high = 0.0F;
    float lat_low = 0.0F;
    float lat_high = 0.0F;
};

std::vector<real_t> surface_depths_mesh(const scene3d::ModelSurface& skin, Vec3 center,
                                        Vec3 radii) {
    std::vector<Vec3> places;
    places.reserve(skin.vertices.size());
    for (const render::Vertex3D& v : skin.vertices) {
        places.push_back({(static_cast<real_t>(v.position[0]) - center.x) / radii.x,
                          (static_cast<real_t>(v.position[1]) - center.y) / radii.y,
                          (static_cast<real_t>(v.position[2]) - center.z) / radii.z});
    }
    struct Triangle {
        std::array<std::uint32_t, 3> corners;
        Angles span;
    };
    std::vector<Triangle> triangles;
    for (std::size_t t = 0; (t * 3) + 2 < skin.indices.size(); ++t) {
        Triangle triangle{
            .corners = {skin.indices[t * 3], skin.indices[(t * 3) + 1], skin.indices[(t * 3) + 2]},
            .span = {.lon_low = 10.0F, .lon_high = -10.0F, .lat_low = 10.0F, .lat_high = -10.0F}};
        bool front = true;
        for (const std::uint32_t corner : triangle.corners) {
            if (corner >= places.size()) {
                front = false;
                break;
            }
            const Vec3f p = to_float(places[corner]);
            if (p.z < -0.2F) {
                front = false;
                break;
            }
            const float lon = slash::atan2(p.x, p.z);
            const float lat = slash::atan2(p.y, std::sqrt((p.x * p.x) + (p.z * p.z)));
            triangle.span.lon_low = std::min(triangle.span.lon_low, lon);
            triangle.span.lon_high = std::max(triangle.span.lon_high, lon);
            triangle.span.lat_low = std::min(triangle.span.lat_low, lat);
            triangle.span.lat_high = std::max(triangle.span.lat_high, lat);
        }
        if (front) {
            triangles.push_back(triangle);
        }
    }
    constexpr float kMargin = 0.02F;
    std::vector<real_t> out;
    out.reserve(ray_directions().size());
    for (std::size_t r = 0; r < ray_directions().size(); ++r) {
        const Vec3 d = ray_directions()[r];
        const float lon = static_cast<float>(r % kLongitudes) / static_cast<float>(kLongitudes - 1);
        const std::size_t row = r / kLongitudes;
        const float lat = static_cast<float>(row) / static_cast<float>(kLatitudes - 1);
        const float ray_lon = ((kLongitudeLow + (kLongitudeSpan * lon)) * kPi) / 180.0F;
        const float ray_lat = ((kLatitudeLow + (kLatitudeSpan * lat)) * kPi) / 180.0F;
        real_t nearest = -1.0F;
        for (const Triangle& triangle : triangles) {
            if (ray_lon < triangle.span.lon_low - kMargin ||
                ray_lon > triangle.span.lon_high + kMargin ||
                ray_lat < triangle.span.lat_low - kMargin ||
                ray_lat > triangle.span.lat_high + kMargin) {
                continue;
            }
            const Vec3 a = places[triangle.corners[0]];
            const Vec3 e1 = places[triangle.corners[1]] - a;
            const Vec3 e2 = places[triangle.corners[2]] - a;
            const Vec3 p = cross(d, e2);
            const real_t det = dot(e1, p);
            if (std::abs(det) < 1e-9F) {
                continue;
            }
            const Vec3 s{-a.x, -a.y, -a.z};
            const real_t u = dot(s, p) / det;
            if (u < 0.0F || u > 1.0F) {
                continue;
            }
            const Vec3 q = cross(s, e1);
            const real_t v = dot(d, q) / det;
            if (v < 0.0F || u + v > 1.0F) {
                continue;
            }
            const real_t t = dot(e2, q) / det;
            if (t > 0.0F && (nearest < 0.0F || t < nearest)) {
                nearest = t;
            }
        }
        out.push_back(nearest);
    }
    return out;
}

std::vector<real_t> surface_depths(const world::SculptedHead& sculpt, Vec3 radii) {
    std::vector<Vec3> places;
    places.reserve(sculpt.positions.size());
    for (const Vec3 p : sculpt.positions) {
        places.push_back({p.x / radii.x, p.y / radii.y, p.z / radii.z});
    }
    struct Triangle {
        std::array<std::uint32_t, 3> corners;
        Angles span;
    };
    std::vector<Triangle> triangles;
    for (std::size_t t = 0; t * 3 + 2 < sculpt.indices.size(); ++t) {
        const world::FaceArea area = sculpt.areas.at(t);
        if (area == world::FaceArea::Mouth || area == world::FaceArea::Hidden) {
            continue;
        }
        Triangle triangle{
            .corners = {sculpt.indices[t * 3], sculpt.indices[(t * 3) + 1],
                        sculpt.indices[(t * 3) + 2]},
            .span = {.lon_low = 10.0F, .lon_high = -10.0F, .lat_low = 10.0F, .lat_high = -10.0F}};
        bool front = true;
        for (const std::uint32_t corner : triangle.corners) {
            const Vec3f p = to_float(places.at(corner));
            if (p.z < -0.2F) {
                front = false;
                break;
            }
            const float lon = slash::atan2(p.x, p.z);
            const float lat = slash::atan2(p.y, std::sqrt((p.x * p.x) + (p.z * p.z)));
            triangle.span.lon_low = std::min(triangle.span.lon_low, lon);
            triangle.span.lon_high = std::max(triangle.span.lon_high, lon);
            triangle.span.lat_low = std::min(triangle.span.lat_low, lat);
            triangle.span.lat_high = std::max(triangle.span.lat_high, lat);
        }
        if (front) {
            triangles.push_back(triangle);
        }
    }
    constexpr float kMargin = 0.02F;
    std::vector<real_t> out;
    out.reserve(ray_directions().size());
    for (std::size_t r = 0; r < ray_directions().size(); ++r) {
        const Vec3 d = ray_directions()[r];
        const float lon = static_cast<float>(r % kLongitudes) / static_cast<float>(kLongitudes - 1);
        const std::size_t row = r / kLongitudes;
        const float lat = static_cast<float>(row) / static_cast<float>(kLatitudes - 1);
        const float ray_lon = ((kLongitudeLow + (kLongitudeSpan * lon)) * kPi) / 180.0F;
        const float ray_lat = ((kLatitudeLow + (kLatitudeSpan * lat)) * kPi) / 180.0F;
        real_t nearest = -1.0F;
        for (const Triangle& triangle : triangles) {
            if (ray_lon < triangle.span.lon_low - kMargin ||
                ray_lon > triangle.span.lon_high + kMargin ||
                ray_lat < triangle.span.lat_low - kMargin ||
                ray_lat > triangle.span.lat_high + kMargin) {
                continue;
            }
            const Vec3 a = places[triangle.corners[0]];
            const Vec3 e1 = places[triangle.corners[1]] - a;
            const Vec3 e2 = places[triangle.corners[2]] - a;
            const Vec3 p = cross(d, e2);
            const real_t det = dot(e1, p);
            if (std::abs(det) < 1e-9F) {
                continue;
            }
            const Vec3 s{-a.x, -a.y, -a.z};
            const real_t u = dot(s, p) / det;
            if (u < 0.0F || u > 1.0F) {
                continue;
            }
            const Vec3 q = cross(s, e1);
            const real_t v = dot(d, q) / det;
            if (v < 0.0F || u + v > 1.0F) {
                continue;
            }
            const real_t t = dot(e2, q) / det;
            if (t > 0.0F && (nearest < 0.0F || t < nearest)) {
                nearest = t;
            }
        }
        out.push_back(nearest);
    }
    return out;
}

std::vector<real_t> profile_front(const world::FaceProfile& profile, Vec3 radii) {
    std::vector<real_t> out(kProfileRows, -1.0F);
    const std::vector<Vec2>& points = profile.points;
    for (std::size_t row = 0; row < kProfileRows; ++row) {
        const real_t y = radii.y * (-1.6F + (3.0F * (static_cast<real_t>(row) + 0.5F) /
                                             static_cast<real_t>(kProfileRows)));
        for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
            const Vec2 a = points[i];
            const Vec2 b = points[j];
            if ((a.y > y) != (b.y > y)) {
                const real_t x = a.x + ((b.x - a.x) * (y - a.y) / (b.y - a.y));
                out[row] = std::max(out[row], x / radii.z);
            }
        }
    }
    return out;
}

Measures measure_standard_head(const scene3d::FaceBase& base, const scene3d::StandardHead& built) {
    Measures out;
    out.standard = true;
    out.region_sigmas.assign(base.region_sliders.size(), 0.0);
    for (std::size_t i = 0; i < base.region_sliders.size() && i < built.measures.size(); ++i) {
        if (base.region_sliders[i].sigma > 0.0) {
            out.region_sigmas[i] = built.measures[i] / base.region_sliders[i].sigma;
        }
    }
    const world::StandardHeadInfo info = scene3d::standard_head_info(built);
    const Vec3 radii{std::max<real_t>(info.width * 0.5F, 0.05F),
                     std::max<real_t>(info.height * 0.5F, 0.05F),
                     std::max<real_t>(info.depth * 0.5F, 0.05F)};
    if (!built.model.meshes.empty() && !built.model.meshes[0].surfaces.empty()) {
        const scene3d::ModelSurface& skin = built.model.meshes[0].surfaces[0];
        float min_x = 1e9F;
        float max_x = -1e9F;
        float max_y = -1e9F;
        float min_z = 1e9F;
        float max_z = -1e9F;
        for (const render::Vertex3D& v : skin.vertices) {
            min_x = std::min(min_x, v.position[0]);
            max_x = std::max(max_x, v.position[0]);
            max_y = std::max(max_y, v.position[1]);
            min_z = std::min(min_z, v.position[2]);
            max_z = std::max(max_z, v.position[2]);
        }
        const Vec3 center{static_cast<real_t>(0.5F * (min_x + max_x)),
                          static_cast<real_t>(max_y - (info.height * 0.5F)),
                          static_cast<real_t>(0.5F * (min_z + max_z))};
        out.depth = surface_depths_mesh(skin, center, radii);
    }
    if (info.profile.points.size() >= 3) {
        out.profile = profile_front(info.profile, radii);
    }
    return out;
}

Result<Measures> measure(Session& session, const world::CharacterFace& face,
                         const world::FileReader& read) {
    if (face.head == "standard") {
        const scene3d::ModelReader model_read =
            read ? scene3d::ModelReader([&read](std::string_view p) { return read(p); })
                 : scene3d::ModelReader{};
        auto ensured = ensure_face_base(session);
        if (!ensured) {
            return ensured.error();
        }
        auto built = face.baked.empty()
                         ? scene3d::build_standard_head(*ensured.value(), face, model_read)
                         : scene3d::resolve_standard_head(face, model_read);
        if (!built) {
            return built.error();
        }
        if (built.value().measures.empty() &&
            built.value().rest.size() == ensured.value()->vertex_count()) {
            built.value().measures = scene3d::measure_face(*ensured.value(), built.value().rest);
        }
        return measure_standard_head(*ensured.value(), built.value());
    }
    const world::HeadShape head;
    Measures out;
    out.depth = surface_depths(world::sculpt_head(face, head), head.radii);
    const world::FaceProfile profile = world::face_profile(face, head);
    if (profile.points.size() >= 3) {
        out.profile = profile_front(profile, head.radii);
    }
    return out;
}

struct Apart {
    real_t shape = 0.0F;
    real_t profile = 0.0F;
};

real_t most_apart(const std::vector<real_t>& a, const std::vector<real_t>& b) {
    std::vector<real_t> differences;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i] >= 0.0F && b[i] >= 0.0F) {
            differences.push_back(std::abs(a[i] - b[i]));
        }
    }
    if (differences.empty()) {
        return 0.0F;
    }
    std::ranges::sort(differences, std::greater<>());
    const std::size_t top = std::max<std::size_t>(1, differences.size() / 10);
    real_t sum = 0.0F;
    for (std::size_t i = 0; i < top; ++i) {
        sum += differences[i];
    }
    return 100.0F * sum / static_cast<real_t>(top);
}

Apart apart(const Measures& a, const Measures& b) {
    if (a.standard && b.standard && !a.region_sigmas.empty() &&
        a.region_sigmas.size() == b.region_sigmas.size()) {
        double max_sig = 0.0;
        for (std::size_t i = 0; i < a.region_sigmas.size(); ++i) {
            max_sig = std::max(max_sig, std::abs(a.region_sigmas[i] - b.region_sigmas[i]));
        }
        return {.shape = static_cast<real_t>(max_sig), .profile = most_apart(a.profile, b.profile)};
    }
    return {.shape = most_apart(a.depth, b.depth), .profile = most_apart(a.profile, b.profile)};
}

struct Rules {
    std::string id;
    json::Value entry;
    real_t shape = kDefaultShape;
    real_t profile = 0.0F;
    std::vector<std::string> styles;
    std::optional<std::vector<std::string>> marks;
    std::optional<std::int64_t> max_marks;
    std::map<std::string, std::pair<float, float>, std::less<>> controls;
    std::string palette_id;
    std::vector<std::array<int, 3>> palette;
    int tolerance = 0;
};

std::vector<std::string> texts_of(const json::Value& entry, std::string_view name) {
    std::vector<std::string> out;
    if (const json::Value* list = entry.find(name); list != nullptr && list->is_array()) {
        for (const json::Value& item : list->as_array()) {
            if (item.is_string()) {
                out.push_back(item.as_string());
            }
        }
    }
    return out;
}

std::string unknown_control_message(std::string_view name) {
    std::vector<std::string_view> names;
    for (const world::FaceControl& control : world::face_controls()) {
        names.push_back(control.name);
    }
    std::string message = quoted(name) + " isn't a sculpt control";
    if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
    return message;
}

struct Storyboard {
    std::vector<Rules> rules;
    std::vector<json::Value> problems;
};

Result<Storyboard> load_rules(Session& session) {
    auto loaded = storyboard::load(
        [&session](std::string_view path) { return session.read_project_file(path); });
    if (!loaded) {
        return loaded.error();
    }
    Storyboard out;
    const json::Object& entries = loaded.value().entries;
    for (const auto& [id, entry] : entries) {
        if (!std::string_view(id).starts_with(kRulesKind)) {
            continue;
        }
        Rules rules;
        rules.id = id;
        rules.entry = entry;
        if (const json::Value* value = entry.find("shape_difference");
            value != nullptr && value->is_number()) {
            rules.shape = static_cast<real_t>(value->as_double());
        }
        if (const json::Value* value = entry.find("profile_difference");
            value != nullptr && value->is_number()) {
            rules.profile = static_cast<real_t>(value->as_double());
        }
        rules.styles = texts_of(entry, "styles");
        if (entry.find("marks") != nullptr) {
            rules.marks = texts_of(entry, "marks");
        }
        if (const json::Value* most = entry.find("max_marks"); most != nullptr && most->is_int()) {
            rules.max_marks = most->as_int();
        }
        if (const json::Value* controls = entry.find("controls");
            controls != nullptr && controls->is_object()) {
            for (const auto& [name, range] : controls->as_object()) {
                if (!world::face_control_index(name)) {
                    std::string message = unknown_control_message(name);
                    std::string pointer = "/entries/";
                    pointer += id;
                    pointer += "/controls/";
                    pointer += name;
                    out.problems.push_back(
                        failure("storyboard/design.json", pointer, std::move(message)));
                    continue;
                }
                if (range.is_array() && range.as_array().size() == 2 &&
                    range.as_array()[0].is_number() && range.as_array()[1].is_number()) {
                    rules.controls[name] = {static_cast<float>(range.as_array()[0].as_double()),
                                            static_cast<float>(range.as_array()[1].as_double())};
                }
            }
        }
        if (const json::Value* palette = entry.find("palette");
            palette != nullptr && palette->is_string()) {
            rules.palette_id = palette->as_string();
            if (const auto found = entries.find(rules.palette_id); found != entries.end()) {
                if (const json::Value* colors = found->second.find("colors");
                    colors != nullptr && colors->is_object()) {
                    for (const auto& [name, color] : colors->as_object()) {
                        if (auto rgb = hex_color(color)) {
                            rules.palette.push_back(*rgb);
                        }
                    }
                }
                if (const json::Value* tolerance = found->second.find("tolerance");
                    tolerance != nullptr && tolerance->is_int()) {
                    rules.tolerance = static_cast<int>(tolerance->as_int());
                }
            }
        }
        out.rules.push_back(std::move(rules));
    }
    return out;
}

std::vector<const Rules*> rules_for(const std::vector<Rules>& all, std::string_view path) {
    std::vector<const Rules*> out;
    for (const Rules& rules : all) {
        if (covers(rules.entry, path)) {
            out.push_back(&rules);
        }
    }
    return out;
}

bool in_palette(const Rules& rules, Vec4 color) {
    const auto byte = [](float v) {
        return static_cast<int>(std::lround(std::clamp(v, 0.0F, 1.0F) * 255.0F));
    };
    const std::array<int, 3> rgb{byte(color.x), byte(color.y), byte(color.z)};
    return std::ranges::any_of(rules.palette, [&](const std::array<int, 3>& allowed) {
        return std::abs(allowed[0] - rgb[0]) <= rules.tolerance &&
               std::abs(allowed[1] - rgb[1]) <= rules.tolerance &&
               std::abs(allowed[2] - rgb[2]) <= rules.tolerance;
    });
}

struct Face {
    std::string path;
    std::string pointer;
    world::CharacterFace face;
    Measures measures;
};

Result<std::vector<std::string>> face_files(Session& session) {
    auto listed = platform::list_files(session.options().project_root, [](std::string_view folder) {
        return folder != "build/" && folder != "storyboard/" && folder != ".slash/";
    });
    if (!listed) {
        return listed.error();
    }
    std::vector<std::string> out;
    for (std::string& path : listed.value()) {
        if (world::is_face_path(path) || world::is_character_path(path)) {
            out.push_back(std::move(path));
        }
    }
    return out;
}

void named_faces(const json::Value& face, std::set<std::string, std::less<>>& named) {
    for (const std::string_view key : {"extends", "from"}) {
        if (const std::string name = text_of(face, key); !name.empty()) {
            named.insert(name);
        }
    }
    if (const json::Value* blend = field(face, "blend"); blend != nullptr && blend->is_array()) {
        for (const json::Value& item : blend->as_array()) {
            if (const std::string name = text_of(item, "face"); !name.empty()) {
                named.insert(name);
            }
        }
    }
}

bool designed(const json::Value& face) {
    return std::ranges::any_of(
        std::array<std::string_view, 11>{"from", "controls", "carves", "blend", "style", "head",
                                         "identity", "regions", "drags", "sculpt", "baked"},
        [&](std::string_view key) { return field(face, key) != nullptr; });
}

struct Cast {
    std::vector<Face> faces;
    std::vector<json::Value> problems;
};

Cast read_cast(Session& session, const std::vector<std::string>& files) {
    const world::FileReader read = reader_of(session);
    struct Read {
        std::string path;
        std::string pointer;
        json::Value doc;
    };
    std::vector<Read> found;
    std::set<std::string, std::less<>> named;
    Cast out;
    for (const std::string& path : files) {
        auto text = read(path);
        if (!text) {
            continue;
        }
        auto doc = json::parse(text.value());
        if (!doc) {
            if (world::is_face_path(path)) {
                out.problems.push_back(failure(path, "", doc.error().message));
            }
            continue;
        }
        if (world::is_face_path(path)) {
            for (const json::ValidationError& problem : world::validate_face(doc.value())) {
                out.problems.push_back(failure(path, problem.path, problem.message));
            }
            named_faces(doc.value(), named);
            found.push_back({.path = path, .pointer = "", .doc = std::move(doc).value()});
            continue;
        }
        auto resolved = world::resolve_character(doc.value(), read);
        if (!resolved) {
            continue;
        }
        const json::Value* face = field(resolved.value(), "face");
        if (face == nullptr || !designed(*face)) {
            continue;
        }
        named_faces(*face, named);
        found.push_back({.path = path, .pointer = "/face", .doc = std::move(doc).value()});
    }
    for (Read& item : found) {
        if (item.pointer.empty() && named.contains(item.path)) {
            continue;
        }
        world::CharacterFace face;
        if (item.pointer.empty()) {
            auto parsed = world::parse_face(item.doc, read);
            if (!parsed) {
                out.problems.push_back(failure(item.path, "", parsed.error().message));
                continue;
            }
            face = std::move(parsed).value();
        } else {
            auto recipe = world::parse_character(item.doc, read);
            if (!recipe) {
                continue;
            }
            face = std::move(recipe.value().face);
        }
        auto measured = measure(session, face, read);
        if (!measured) {
            out.problems.push_back(failure(item.path, item.pointer, measured.error().message));
            continue;
        }
        Face entry{.path = std::move(item.path),
                   .pointer = std::move(item.pointer),
                   .face = std::move(face),
                   .measures = std::move(measured).value()};
        out.faces.push_back(std::move(entry));
    }
    return out;
}

void check_rules(const Face& face, const Rules& rules, std::vector<json::Value>& errors) {
    const world::CharacterFace& f = face.face;
    if (!rules.styles.empty() && std::ranges::find(rules.styles, f.style) == rules.styles.end()) {
        std::string allowed;
        for (const std::string& style : rules.styles) {
            allowed += (allowed.empty() ? "" : ", ") + style;
        }
        errors.push_back(failure(face.path, face.pointer + "/style",
                                 "is " + f.style + "; " + rules.id + " asks " + allowed));
    }
    if (f.head != "standard") {
        for (const auto& [name, range] : rules.controls) {
            const float value = f.control(name);
            if (value < range.first - 1e-4F || value > range.second + 1e-4F) {
                errors.push_back(failure(face.path, face.pointer + "/controls/" + name,
                                         "is " + number_text(value) + "; " + rules.id +
                                             " keeps it " + number_text(range.first) + " to " +
                                             number_text(range.second)));
            }
        }
    }
    if (rules.max_marks && static_cast<std::int64_t>(f.marks.size()) > *rules.max_marks) {
        errors.push_back(failure(face.path, face.pointer + "/marks",
                                 std::to_string(f.marks.size()) + " marks; " + rules.id +
                                     " allows " + std::to_string(*rules.max_marks)));
    }
    for (std::size_t i = 0; i < f.marks.size(); ++i) {
        if (rules.marks && std::ranges::find(*rules.marks, f.marks[i].kind) == rules.marks->end()) {
            errors.push_back(failure(
                face.path, face.pointer + "/marks/" + std::to_string(i) + "/kind",
                quoted(f.marks[i].kind) + " marks aren't among those " + rules.id + " allows"));
        }
    }
    if (rules.palette.empty()) {
        return;
    }
    const auto check = [&](Vec4 color, std::string pointer) {
        if (!in_palette(rules, color)) {
            errors.push_back(failure(face.path, face.pointer + std::move(pointer),
                                     "isn't a color of " + rules.palette_id + ", which " +
                                         rules.id + " keeps faces to"));
        }
    };
    check(f.eyes, "/eyes");
    check(f.lips, "/lips");
    if (f.brows.color.w > 0.0F) {
        check(f.brows.color, "/brows/color");
    }
    for (std::size_t i = 0; i < f.marks.size(); ++i) {
        if (f.marks[i].color.w > 0.0F) {
            check(f.marks[i].color, "/marks/" + std::to_string(i) + "/color");
        }
    }
}

struct Asked {
    real_t shape = kDefaultShape;
    real_t profile = 0.0F;
    std::string by = "the default";
};

Asked asked(const std::vector<const Rules*>& covering) {
    Asked out;
    for (const Rules* rule : covering) {
        if (rule->shape >= out.shape || rule->profile > out.profile) {
            out.by = rule->id;
        }
        out.shape = std::max(out.shape, rule->shape);
        out.profile = std::max(out.profile, rule->profile);
    }
    return out;
}

Reply face_check(Session& session, const json::Value& params) {
    auto files = face_files(session);
    if (!files) {
        return Reply::failure(files.error());
    }
    std::vector<std::string> checked;
    if (const json::Value* paths = params.find("paths"); paths != nullptr) {
        for (const json::Value& path : paths->as_array()) {
            const std::string& name = path.as_string();
            if (!world::is_face_path(name) && !world::is_character_path(name)) {
                return param_error(code::kInvalidParams, "/paths",
                                   quoted(name) + " is neither a .face.json nor a "
                                                  ".character.json file");
            }
            checked.push_back(name);
            if (std::ranges::find(files.value(), name) == files.value().end()) {
                files.value().push_back(name);
            }
        }
    }
    const bool all = checked.empty();
    const auto mine = [&](const std::string& path) {
        return all || std::ranges::find(checked, path) != checked.end();
    };
    auto rules = load_rules(session);
    if (!rules) {
        return Reply::failure(rules.error());
    }
    Cast cast = read_cast(session, files.value());
    std::vector<json::Value> errors;
    if (all) {
        errors = rules.value().problems;
    }
    for (json::Value& problem : cast.problems) {
        if (mine(problem.find("file")->as_string())) {
            errors.push_back(std::move(problem));
        }
    }
    const bool measures = params.find("measures") != nullptr && params.find("measures")->as_bool();
    json::Array pairs;
    std::vector<Face>& faces = cast.faces;
    for (std::size_t a = 0; a < faces.size(); ++a) {
        if (!mine(faces[a].path)) {
            continue;
        }
        const std::vector<const Rules*> covering = rules_for(rules.value().rules, faces[a].path);
        for (const Rules* rule : covering) {
            check_rules(faces[a], *rule, errors);
        }
        const Asked asks = asked(covering);
        for (std::size_t b = 0; b < faces.size(); ++b) {
            if (a == b || (mine(faces[b].path) && faces[b].path < faces[a].path)) {
                continue;
            }
            const Apart measured = apart(faces[a].measures, faces[b].measures);
            if (measures) {
                json::Value pair;
                pair["a"] = faces[a].path;
                pair["b"] = faces[b].path;
                pair["shape"] = rounded(measured.shape, 100.0);
                pair["profile"] = rounded(measured.profile, 100.0);
                pairs.push_back(std::move(pair));
            }
            if (measured.shape < asks.shape) {
                const bool both_std = faces[a].measures.standard && faces[b].measures.standard;
                errors.push_back(failure(
                    faces[a].path, faces[a].pointer,
                    both_std ? "its face is too like " + faces[b].path +
                                   "'s: " + number_text(measured.shape) + " sigma apart, and " +
                                   asks.by + " asks " + number_text(asks.shape) +
                                   "; change its regions or identity"
                             : "its face is too like " + faces[b].path +
                                   "'s: " + number_text(measured.shape) + "% apart, and " +
                                   asks.by + " asks " + number_text(asks.shape) +
                                   "%; change its sculpt controls or carves"));
            }
            if (asks.profile > 0.0F && measured.profile < asks.profile) {
                errors.push_back(
                    failure(faces[a].path, faces[a].pointer,
                            "its profile is too like " + faces[b].path +
                                "'s: " + number_text(measured.profile) + "% apart, and " + asks.by +
                                " asks " + number_text(asks.profile) + "%" +
                                "; change its nose, brow, lips or chin, which the side shows"));
            }
        }
    }
    json::Value result;
    result["faces"] = static_cast<std::int64_t>(faces.size());
    json::Array list;
    for (json::Value& error : errors) {
        list.push_back(std::move(error));
    }
    result["errors"] = std::move(list);
    if (measures) {
        result["pairs"] = std::move(pairs);
    }
    return Reply::success(std::move(result));
}

struct Random {
    std::uint64_t state;

    std::uint64_t next() {
        state += 0x9e3779b97f4a7c15ULL;
        std::uint64_t z = state;
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }
    float unit() { return static_cast<float>(next() >> 40U) / 16777216.0F; }
    float between(float low, float high) { return low + ((high - low) * unit()); }
    float gaussian() {
        const float u1 = std::max(1e-6F, unit());
        const float u2 = unit();
        const float r = std::sqrt(-2.0F * slash::ln(u1));
        const Vec2f cs = cos_sin(2.0F * kPi * u2);
        return r * cs.x;
    }
    std::size_t pick(std::size_t count) {
        return static_cast<std::size_t>(next() % static_cast<std::uint64_t>(count));
    }
};

struct Lean {
    std::string_view control;
    float value;
};

struct Trait {
    std::string_view word;
    std::array<Lean, 6> leans;
    float wrinkles = -1.0F;
};

const std::vector<Trait>& traits() {
    static const std::vector<Trait> list = {
        {.word = "old",
         .leans = {{{"cheeks.hollow", 0.35F},
                    {"eyes.hooded", 0.5F},
                    {"ears.size", 0.25F},
                    {"nose.length", 0.25F},
                    {"lips.upper", -0.3F},
                    {"mouth.corners", -0.2F}}},
         .wrinkles = 0.75F},
        {.word = "young",
         .leans = {{{"cheeks.fullness", 0.4F},
                    {"eyes.size", 0.3F},
                    {"nose.length", -0.3F},
                    {"chin.length", -0.2F},
                    {"jaw.angle", -0.2F},
                    {"", 0.0F}}},
         .wrinkles = 0.0F},
        {.word = "child",
         .leans = {{{"cheeks.fullness", 0.7F},
                    {"eyes.size", 0.6F},
                    {"nose.length", -0.6F},
                    {"chin.length", -0.5F},
                    {"face.length", -0.5F},
                    {"jaw.width", -0.3F}}},
         .wrinkles = 0.0F},
        {.word = "stern",
         .leans = {{{"brow.ridge", 0.45F},
                    {"brow.height", -0.35F},
                    {"mouth.corners", -0.45F},
                    {"jaw.angle", 0.25F},
                    {"lips.upper", -0.2F},
                    {"", 0.0F}}}},
        {.word = "kind",
         .leans = {{{"mouth.corners", 0.45F},
                    {"cheeks.fullness", 0.25F},
                    {"eyes.openness", 0.2F},
                    {"brow.height", 0.15F},
                    {"jaw.angle", -0.2F},
                    {"", 0.0F}}}},
        {.word = "sly",
         .leans = {{{"eyes.tilt", 0.45F},
                    {"eyes.openness", -0.35F},
                    {"mouth.corners", 0.2F},
                    {"chin.length", 0.25F},
                    {"brow.tilt", 0.4F},
                    {"", 0.0F}}}},
        {.word = "tired",
         .leans = {{{"eyes.hooded", 0.55F},
                    {"eyes.openness", -0.35F},
                    {"mouth.corners", -0.25F},
                    {"cheeks.hollow", 0.2F},
                    {"", 0.0F},
                    {"", 0.0F}}},
         .wrinkles = 0.3F},
        {.word = "tough",
         .leans = {{{"jaw.width", 0.5F},
                    {"jaw.angle", 0.55F},
                    {"brow.ridge", 0.5F},
                    {"nose.width", 0.3F},
                    {"neck.width", 0.45F},
                    {"chin.width", 0.3F}}}},
        {.word = "noble",
         .leans = {{{"cheeks.bones", 0.5F},
                    {"nose.bridge", 0.45F},
                    {"jaw.angle", 0.2F},
                    {"face.length", 0.25F},
                    {"chin.protrusion", 0.2F},
                    {"", 0.0F}}}},
        {.word = "gaunt",
         .leans = {{{"cheeks.hollow", 0.65F},
                    {"cheeks.fullness", -0.5F},
                    {"face.width", -0.3F},
                    {"cheeks.bones", 0.35F},
                    {"eyes.depth", 0.35F},
                    {"", 0.0F}}}},
        {.word = "round",
         .leans = {{{"cheeks.fullness", 0.7F},
                    {"face.width", 0.45F},
                    {"jaw.angle", -0.45F},
                    {"chin.length", -0.3F},
                    {"neck.width", 0.3F},
                    {"", 0.0F}}}},
        {.word = "weathered",
         .leans = {{{"eyes.hooded", 0.25F},
                    {"cheeks.hollow", 0.2F},
                    {"", 0.0F},
                    {"", 0.0F},
                    {"", 0.0F},
                    {"", 0.0F}}},
         .wrinkles = 0.45F},
    };
    return list;
}

const std::map<std::string_view, std::string_view>& trait_words() {
    static const std::map<std::string_view, std::string_view> words = {
        {"old", "old"},       {"elderly", "old"},         {"aged", "old"},
        {"ancient", "old"},   {"grizzled", "old"},        {"elder", "old"},
        {"young", "young"},   {"youthful", "young"},      {"teen", "young"},
        {"teenage", "young"}, {"boyish", "young"},        {"girlish", "young"},
        {"child", "child"},   {"kid", "child"},           {"childlike", "child"},
        {"stern", "stern"},   {"severe", "stern"},        {"grim", "stern"},
        {"serious", "stern"}, {"harsh", "stern"},         {"scowling", "stern"},
        {"kind", "kind"},     {"gentle", "kind"},         {"friendly", "kind"},
        {"warm", "kind"},     {"cheerful", "kind"},       {"jolly", "kind"},
        {"sly", "sly"},       {"cunning", "sly"},         {"shifty", "sly"},
        {"sneaky", "sly"},    {"tired", "tired"},         {"weary", "tired"},
        {"sleepy", "tired"},  {"tough", "tough"},         {"rugged", "tough"},
        {"brutish", "tough"}, {"brawny", "tough"},        {"warrior", "tough"},
        {"soldier", "tough"}, {"fighter", "tough"},       {"noble", "noble"},
        {"regal", "noble"},   {"aristocratic", "noble"},  {"elegant", "noble"},
        {"gaunt", "gaunt"},   {"haggard", "gaunt"},       {"skinny", "gaunt"},
        {"round", "round"},   {"chubby", "round"},        {"plump", "round"},
        {"portly", "round"},  {"weathered", "weathered"}, {"wrinkled", "weathered"},
    };
    return words;
}

enum class Change : std::uint8_t {
    Bigger,
    Smaller,
    Wider,
    Narrower,
    Higher,
    Lower,
    Sharper,
    Softer,
    Fuller,
    Thinner,
    Deeper
};

const std::map<std::string_view, Change>& modifiers() {
    static const std::map<std::string_view, Change> words = {
        {"big", Change::Bigger},       {"large", Change::Bigger},   {"long", Change::Bigger},
        {"prominent", Change::Bigger}, {"huge", Change::Bigger},    {"small", Change::Smaller},
        {"little", Change::Smaller},   {"tiny", Change::Smaller},   {"short", Change::Smaller},
        {"wide", Change::Wider},       {"broad", Change::Wider},    {"narrow", Change::Narrower},
        {"high", Change::Higher},      {"low", Change::Lower},      {"sharp", Change::Sharper},
        {"angular", Change::Sharper},  {"strong", Change::Sharper}, {"square", Change::Sharper},
        {"defined", Change::Sharper},  {"heavy", Change::Sharper},  {"soft", Change::Softer},
        {"weak", Change::Softer},      {"rounded", Change::Softer}, {"full", Change::Fuller},
        {"plump", Change::Fuller},     {"thick", Change::Fuller},   {"thin", Change::Thinner},
        {"deep", Change::Deeper},      {"sunken", Change::Deeper},  {"hollow", Change::Deeper},
    };
    return words;
}

std::vector<Lean> feature_leans(std::string_view feature, Change change) {
    const float sign =
        (change == Change::Smaller || change == Change::Narrower || change == Change::Lower ||
         change == Change::Softer || change == Change::Thinner)
            ? -1.0F
            : 1.0F;
    const bool size = change == Change::Bigger || change == Change::Smaller;
    const bool width = change == Change::Wider || change == Change::Narrower;
    if (feature == "nose") {
        if (width) {
            return {{"nose.width", 0.6F * sign}};
        }
        if (change == Change::Higher || change == Change::Sharper) {
            return {{"nose.bridge", 0.6F}};
        }
        return {{"nose.length", 0.6F * sign}, {"nose.tip", 0.3F * sign}};
    }
    if (feature == "eyes") {
        if (width) {
            return {{"eyes.spacing", 0.6F * sign}};
        }
        if (change == Change::Deeper) {
            return {{"eyes.depth", 0.7F}};
        }
        if (change == Change::Higher || change == Change::Lower) {
            return {{"eyes.height", 0.5F * sign}};
        }
        return {{"eyes.size", 0.6F * sign}, {"eyes.openness", 0.3F * sign}};
    }
    if (feature == "lips") {
        return {{"lips.upper", 0.6F * sign}, {"lips.lower", 0.6F * sign}};
    }
    if (feature == "mouth") {
        if (change == Change::Higher || change == Change::Lower) {
            return {{"mouth.height", 0.5F * sign}};
        }
        return {{"mouth.width", 0.6F * sign}};
    }
    if (feature == "jaw") {
        if (size || width) {
            return {{"jaw.width", 0.6F * sign}};
        }
        return {{"jaw.width", 0.4F * sign}, {"jaw.angle", 0.6F * sign}};
    }
    if (feature == "chin") {
        if (width) {
            return {{"chin.width", 0.6F * sign}};
        }
        if (change == Change::Sharper || change == Change::Softer) {
            return {{"chin.protrusion", 0.6F * sign}};
        }
        return {{"chin.length", 0.6F * sign}};
    }
    if (feature == "cheekbones") {
        return {{"cheeks.bones", 0.6F * sign}};
    }
    if (feature == "cheeks") {
        if (change == Change::Deeper) {
            return {{"cheeks.hollow", 0.7F}};
        }
        return {{"cheeks.fullness", 0.6F * sign}};
    }
    if (feature == "brow") {
        if (change == Change::Higher || change == Change::Lower) {
            return {{"brow.height", 0.6F * sign}};
        }
        return {{"brow.ridge", 0.6F * sign}};
    }
    if (feature == "forehead") {
        return {{"forehead.height", 0.6F * sign}};
    }
    if (feature == "ears") {
        return {{"ears.size", 0.6F * sign}};
    }
    if (feature == "face") {
        if (width) {
            return {{"face.width", 0.6F * sign}};
        }
        return {{"face.length", 0.6F * sign}};
    }
    if (feature == "head") {
        return {{"head.width", 0.4F * sign}, {"head.height", 0.4F * sign}};
    }
    if (feature == "neck") {
        return {{"neck.width", 0.6F * sign}};
    }
    return {};
}

const std::map<std::string_view, std::string_view>& feature_words() {
    static const std::map<std::string_view, std::string_view> words = {
        {"nose", "nose"},     {"eyes", "eyes"},
        {"eye", "eyes"},      {"lips", "lips"},
        {"lip", "lips"},      {"mouth", "mouth"},
        {"jaw", "jaw"},       {"jawline", "jaw"},
        {"chin", "chin"},     {"cheekbones", "cheekbones"},
        {"cheeks", "cheeks"}, {"brow", "brow"},
        {"brows", "brow"},    {"forehead", "forehead"},
        {"ears", "ears"},     {"face", "face"},
        {"head", "head"},     {"neck", "neck"},
    };
    return words;
}

const std::map<std::string_view, std::vector<Lean>>& shape_words() {
    static const std::map<std::string_view, std::vector<Lean>> words = {
        {"hooked", {{"nose.hook", 0.75F}, {"nose.length", 0.3F}}},
        {"aquiline", {{"nose.hook", 0.6F}, {"nose.bridge", 0.5F}}},
        {"roman", {{"nose.hook", 0.5F}, {"nose.bridge", 0.6F}}},
        {"button", {{"nose.upturn", 0.6F}, {"nose.length", -0.45F}, {"nose.tip", 0.3F}}},
        {"upturned", {{"nose.upturn", 0.7F}}},
        {"snub", {{"nose.upturn", 0.6F}, {"nose.length", -0.4F}}},
        {"cleft", {{"chin.cleft", 0.8F}}},
        {"dimpled", {{"chin.cleft", 0.5F}}},
        {"hooded", {{"eyes.hooded", 0.75F}}},
        {"almond", {{"eyes.tilt", 0.4F}, {"eyes.openness", -0.2F}}},
        {"protruding", {{"ears.angle", 0.7F}}},
        {"pointed", {{"chin.width", -0.5F}, {"chin.length", 0.3F}}},
        {"bulbous", {{"nose.tip", 0.8F}, {"nose.width", 0.3F}}},
        {"flat", {{"nose.bridge", -0.6F}, {"nose.width", 0.3F}}},
        {"crooked", {{"nose.hook", 0.3F}}},
        {"smiling", {{"mouth.corners", 0.6F}}},
        {"frowning", {{"mouth.corners", -0.6F}}},
        {"wide-set", {{"eyes.spacing", 0.6F}}},
        {"close-set", {{"eyes.spacing", -0.6F}}},
        {"deep-set", {{"eyes.depth", 0.7F}}},
        {"high-cheekboned", {{"cheeks.bones", 0.6F}}},
        {"square-jawed", {{"jaw.width", 0.5F}, {"jaw.angle", 0.6F}}},
        {"lantern-jawed", {{"jaw.width", 0.4F}, {"chin.length", 0.6F}}},
    };
    return words;
}

struct Extra {
    std::string_view word;
    std::string_view mark;
    std::string_view beard;
    std::string_view brows;
    std::string_view style;
    bool adjective = false;
};

const std::vector<Extra>& extras() {
    static const std::vector<Extra> list = {
        {.word = "scar", .mark = "scar", .beard = "", .brows = "", .style = ""},
        {.word = "scarred",
         .mark = "scar",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "freckles", .mark = "freckles", .beard = "", .brows = "", .style = ""},
        {.word = "freckled",
         .mark = "freckles",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "mole", .mark = "mole", .beard = "", .brows = "", .style = ""},
        {.word = "tattoo", .mark = "tattoo", .beard = "", .brows = "", .style = ""},
        {.word = "tattooed",
         .mark = "tattoo",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "warpaint", .mark = "paint", .beard = "", .brows = "", .style = ""},
        {.word = "painted",
         .mark = "paint",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "burn", .mark = "burn", .beard = "", .brows = "", .style = ""},
        {.word = "burned",
         .mark = "burn",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "bruise", .mark = "bruise", .beard = "", .brows = "", .style = ""},
        {.word = "bruised",
         .mark = "bruise",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "wound", .mark = "wound", .beard = "", .brows = "", .style = ""},
        {.word = "wounded",
         .mark = "wound",
         .beard = "",
         .brows = "",
         .style = "",
         .adjective = true},
        {.word = "birthmark", .mark = "birthmark", .beard = "", .brows = "", .style = ""},
        {.word = "rash", .mark = "rash", .beard = "", .brows = "", .style = ""},
        {.word = "beard", .mark = "", .beard = "short", .brows = "", .style = ""},
        {.word = "bearded", .mark = "", .beard = "short", .brows = "", .style = ""},
        {.word = "stubble", .mark = "", .beard = "stubble", .brows = "", .style = ""},
        {.word = "stubbled", .mark = "", .beard = "stubble", .brows = "", .style = ""},
        {.word = "unshaven", .mark = "", .beard = "stubble", .brows = "", .style = ""},
        {.word = "clean-shaven", .mark = "", .beard = "none", .brows = "", .style = ""},
        {.word = "beardless", .mark = "", .beard = "none", .brows = "", .style = ""},
        {.word = "arched", .mark = "", .beard = "", .brows = "arched", .style = ""},
        {.word = "bushy", .mark = "", .beard = "", .brows = "straight", .style = ""},
        {.word = "toon", .mark = "", .beard = "", .brows = "", .style = "toon"},
        {.word = "cartoon", .mark = "", .beard = "", .brows = "", .style = "toon"},
        {.word = "cartoony", .mark = "", .beard = "", .brows = "", .style = "toon"},
        {.word = "stylized", .mark = "", .beard = "", .brows = "", .style = "stylized"},
        {.word = "painterly", .mark = "", .beard = "", .brows = "", .style = "painterly"},
        {.word = "low-poly", .mark = "", .beard = "", .brows = "", .style = "low_poly"},
        {.word = "realistic", .mark = "", .beard = "", .brows = "", .style = "realistic"},
    };
    return list;
}

bool filler(std::string_view word) {
    static constexpr std::array<std::string_view, 32> kWords{
        "a",     "an",     "the",      "and",      "with",   "of",   "in",      "on",
        "her",   "his",    "their",    "its",      "who",    "is",   "has",     "very",
        "quite", "rather", "slightly", "somewhat", "but",    "to",   "from",    "by",
        "for",   "or",     "man",      "woman",    "person", "face", "looking", "one"};
    return std::ranges::find(kWords, word) != kWords.end();
}

void lean_trait(Wish& wish, const Trait& trait) {
    for (const Lean& lean : trait.leans) {
        if (!lean.control.empty()) {
            wish.lean(lean.control, lean.value);
        }
    }
}

}

bool is_face_feature_word(std::string_view word) {
    return feature_words().contains(word);
}

bool is_face_filler_word(std::string_view word) {
    return filler(word);
}

bool is_face_mark_noun(std::string_view word) {
    return std::ranges::any_of(extras(), [&](const Extra& extra) {
        return extra.word == word && !extra.mark.empty() && !extra.adjective;
    });
}

std::vector<std::string> brief_words(std::string_view brief) {
    std::vector<std::string> words;
    std::string word;
    const auto flush = [&] {
        while (!word.empty() && word.back() == '-') {
            word.pop_back();
        }
        if (!word.empty()) {
            words.push_back(std::move(word));
        }
        word.clear();
    };
    for (const char c : brief) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == '-' && !word.empty())) {
            word += c;
        } else if (c >= 'A' && c <= 'Z') {
            word += static_cast<char>(c - 'A' + 'a');
        } else {
            flush();
        }
    }
    flush();
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
        if ((words[i] == "low" && words[i + 1] == "poly") ||
            (words[i] == "clean" && words[i + 1] == "shaven")) {
            words[i] += "-" + words[i + 1];
            words.erase(words.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        }
    }
    return words;
}

Wish read_brief(std::string_view brief) {
    const std::vector<std::string> words = brief_words(brief);
    Wish wish;
    std::optional<Change> pending;
    std::string pending_word;
    const auto flush_pending = [&] {
        if (!pending) {
            return;
        }
        if (const auto trait = trait_words().find(pending_word); trait != trait_words().end()) {
            for (const Trait& t : traits()) {
                if (t.word == trait->second) {
                    lean_trait(wish, t);
                }
            }
            wish.understood.push_back(pending_word);
        } else {
            wish.ignored.push_back(pending_word);
        }
        pending.reset();
    };
    for (const std::string& w : words) {
        if (const auto feature = feature_words().find(w); feature != feature_words().end()) {
            if (pending) {
                for (const Lean& lean : feature_leans(feature->second, *pending)) {
                    wish.lean(lean.control, lean.value);
                }
                std::string phrase = pending_word;
                phrase += " ";
                phrase += w;
                wish.understood.push_back(std::move(phrase));
                pending.reset();
            }
            continue;
        }
        if (const auto modifier = modifiers().find(w); modifier != modifiers().end()) {
            if (pending) {
                wish.ignored.push_back(pending_word);
            }
            pending = modifier->second;
            pending_word = w;
            continue;
        }
        flush_pending();
        if (const auto trait = trait_words().find(w); trait != trait_words().end()) {
            for (const Trait& t : traits()) {
                if (t.word != trait->second) {
                    continue;
                }
                lean_trait(wish, t);
                if (t.wrinkles >= 0.0F) {
                    wish.wrinkles = std::max(wish.wrinkles.value_or(0.0F), t.wrinkles);
                    if (t.wrinkles > 0.4F) {
                        wish.blotches = 0.6F;
                    }
                }
            }
            wish.understood.push_back(w);
            continue;
        }
        if (const auto shape = shape_words().find(w); shape != shape_words().end()) {
            for (const Lean& lean : shape->second) {
                wish.lean(lean.control, lean.value);
            }
            wish.understood.push_back(w);
            continue;
        }
        const auto extra =
            std::ranges::find_if(extras(), [&](const Extra& e) { return e.word == w; });
        if (extra != extras().end()) {
            if (!extra->mark.empty()) {
                wish.marks.emplace_back(extra->mark);
            }
            if (!extra->beard.empty()) {
                wish.beard = std::string(extra->beard);
            }
            if (!extra->brows.empty()) {
                wish.brows = std::string(extra->brows);
            }
            if (!extra->style.empty()) {
                wish.style = std::string(extra->style);
            }
            wish.understood.push_back(w);
            continue;
        }
        if (w == "symmetrical" || w == "symmetric") {
            wish.asymmetry = 0.0F;
            wish.understood.push_back(w);
            continue;
        }
        if (w == "asymmetrical" || w == "asymmetric" || w == "lopsided") {
            wish.asymmetry = 0.6F;
            wish.understood.push_back(w);
            continue;
        }
        if (!filler(w)) {
            wish.ignored.push_back(w);
        }
    }
    flush_pending();
    return wish;
}

std::map<std::string, float, std::less<>> standard_brief_sigmas(std::string_view brief,
                                                                const Wish& wish) {
    std::map<std::string, float, std::less<>> out;
    const std::vector<std::string> words = brief_words(brief);
    const auto add = [&](std::string_view slider, float sigmas) {
        auto [it, inserted] = out.emplace(std::string(slider), sigmas);
        if (!inserted) {
            it->second = std::clamp(it->second + sigmas, -2.5F, 2.5F);
        }
    };
    for (std::size_t i = 0; i < words.size(); ++i) {
        for (const StandardSliderLean& entry : kStandardBriefTable) {
            if (entry.phrase == words[i]) {
                add(entry.slider, entry.sigmas);
            }
        }
        if (i + 1 < words.size()) {
            const std::string pair = words[i] + " " + words[i + 1];
            for (const StandardSliderLean& entry : kStandardBriefTable) {
                if (entry.phrase == pair) {
                    add(entry.slider, entry.sigmas);
                }
            }
        }
    }
    for (const auto& [control, value] : wish.controls) {
        for (const std::string_view target : world::face_slider_alias_targets(control)) {
            if (!out.contains(std::string(target))) {
                add(target, std::clamp(value * 2.0F, -2.5F, 2.5F));
            }
        }
    }
    return out;
}

namespace {

world::FaceMark mark_for(std::string_view kind, Random& random) {
    world::FaceMark mark;
    mark.kind = std::string(kind);
    mark.seed = static_cast<std::uint32_t>(random.next() & 0xFFFFFFFFU);
    const bool left = random.unit() < 0.5F;
    const auto side = [&](std::string_view base) {
        return std::string(base) + (left ? "_left" : "_right");
    };
    if (kind == "scar") {
        static constexpr std::array<std::string_view, 3> kAt{"eye", "cheek", "brow"};
        mark.at = side(kAt.at(random.pick(kAt.size())));
        mark.angle = static_cast<float>(rounded(random.between(50.0F, 110.0F), 1.0));
        mark.length = static_cast<float>(rounded(random.between(0.15F, 0.35F), 100.0));
        mark.pattern = random.unit() < 0.4F ? "stitched" : "";
        mark.age = static_cast<float>(rounded(random.between(0.3F, 0.9F), 100.0));
    } else if (kind == "freckles") {
        mark.at = "nose_bridge";
        mark.offset = {0.0F, -0.05F};
        mark.mirror = false;
        mark.amount = static_cast<float>(rounded(random.between(0.5F, 0.9F), 100.0));
    } else if (kind == "mole") {
        static constexpr std::array<std::string_view, 3> kAt{"mouth_corner", "cheek", "cheekbone"};
        mark.at = side(kAt.at(random.pick(kAt.size())));
        mark.offset = {static_cast<float>(rounded(random.between(-0.04F, 0.04F), 100.0)),
                       static_cast<float>(rounded(random.between(-0.04F, 0.04F), 100.0))};
    } else if (kind == "tattoo") {
        static constexpr std::array<std::string_view, 5> kPatterns{"lines", "dots", "star",
                                                                   "spiral", "teardrop"};
        mark.at = side("cheekbone");
        mark.pattern = std::string(kPatterns.at(random.pick(kPatterns.size())));
    } else if (kind == "paint") {
        static constexpr std::array<std::string_view, 4> kPatterns{"band", "stripes", "chevron",
                                                                   "mask"};
        mark.at = "nose_bridge";
        mark.pattern = std::string(kPatterns.at(random.pick(kPatterns.size())));
        mark.mirror = mark.pattern == "stripes" || mark.pattern == "chevron";
        if (mark.mirror) {
            mark.at = "cheek_right";
        }
    } else if (kind == "wound" || kind == "burn" || kind == "bruise" || kind == "rash" ||
               kind == "birthmark") {
        static constexpr std::array<std::string_view, 3> kAt{"cheek", "cheekbone", "jaw"};
        mark.at = side(kAt.at(random.pick(kAt.size())));
        mark.age = static_cast<float>(rounded(random.between(0.0F, 0.6F), 100.0));
    }
    return mark;
}

world::CharacterFace candidate(const Wish& wish, const std::vector<const Rules*>& covering,
                               const std::string& style, Random& random,
                               const std::map<std::string, float, std::less<>>& fixed) {
    world::CharacterFace face;
    face.style = style;
    face.controls.assign(world::face_controls().size(), 0.0F);
    for (std::size_t i = 0; i < world::face_controls().size(); ++i) {
        const std::string_view name = world::face_controls()[i].name;
        float value = 0.0F;
        if (const auto given = fixed.find(name); given != fixed.end()) {
            value = given->second;
        } else if (const auto lean = wish.controls.find(name); lean != wish.controls.end()) {
            value = lean->second + random.between(-0.15F, 0.15F);
        } else {
            value = random.between(-0.3F, 0.3F);
            if (std::abs(value) < 0.1F) {
                value = 0.0F;
            }
        }
        float low = -1.0F;
        float high = 1.0F;
        for (const Rules* rule : covering) {
            if (const auto range = rule->controls.find(name); range != rule->controls.end()) {
                low = std::max(low, range->second.first);
                high = std::min(high, range->second.second);
            }
        }
        value = std::clamp(value, low, std::max(low, high));
        face.controls[i] = static_cast<float>(rounded(value, 100.0));
    }
    if (wish.wrinkles) {
        face.skin.wrinkles = *wish.wrinkles;
    }
    if (wish.blotches) {
        face.skin.blotches = *wish.blotches;
    }
    if (wish.beard) {
        face.beard = *wish.beard;
    }
    if (wish.brows) {
        face.brows.shape = *wish.brows;
    } else {
        static constexpr std::array<std::string_view, 4> kShapes{"soft", "straight", "arched",
                                                                 "angled"};
        face.brows.shape = std::string(kShapes.at(random.pick(kShapes.size())));
    }
    face.brows.thickness = static_cast<float>(rounded(random.between(0.3F, 0.8F), 100.0));
    face.asymmetry = wish.asymmetry.value_or(
        style == "realistic" ? static_cast<float>(rounded(random.between(0.0F, 0.3F), 100.0))
                             : 0.0F);
    face.seed = static_cast<std::uint32_t>(random.next() & 0xFFFFU);
    for (const std::string& kind : wish.marks) {
        face.marks.push_back(mark_for(kind, random));
    }
    return face;
}

world::CharacterFace
standard_candidate(const scene3d::FaceBase& base, const Wish& wish,
                   const std::map<std::string, float, std::less<>>& brief_sigmas,
                   const std::string& style, Random& random,
                   const std::map<std::string, float, std::less<>>& fixed) {
    world::CharacterFace face;
    face.head = "standard";
    face.style = style;
    for (const scene3d::FaceMode& mode : base.identity) {
        const float w = std::clamp(random.gaussian(), -2.0F, 2.0F);
        const auto r = static_cast<float>(rounded(w, 100.0));
        if (r != 0.0F) {
            face.identity.emplace_back(mode.name, r);
        }
    }
    std::map<std::string, float, std::less<>> target_sigmas = brief_sigmas;
    for (const auto& [control, value] : fixed) {
        for (const std::string_view target : world::face_slider_alias_targets(control)) {
            target_sigmas[std::string(target)] = std::clamp(value * 2.0F, -2.5F, 2.5F);
        }
    }
    for (const auto& [slider_name, sig] : target_sigmas) {
        const auto idx = world::face_slider_index(slider_name);
        if (!idx || *idx >= base.region_sliders.size()) {
            continue;
        }
        const double slider_sigma = base.region_sliders[*idx].sigma;
        if (slider_sigma <= 0.0) {
            continue;
        }
        const float jittered = sig + random.between(-0.15F, 0.15F);
        const auto val =
            static_cast<float>(rounded(static_cast<double>(jittered) * slider_sigma, 10000.0));
        if (val != 0.0F) {
            face.regions.emplace_back(slider_name, val);
        }
    }
    if (wish.wrinkles) {
        face.skin.wrinkles = *wish.wrinkles;
    }
    if (wish.blotches) {
        face.skin.blotches = *wish.blotches;
    }
    if (wish.beard) {
        face.beard = *wish.beard;
    }
    if (wish.brows) {
        face.brows.shape = *wish.brows;
    } else {
        static constexpr std::array<std::string_view, 4> kShapes{"soft", "straight", "arched",
                                                                 "angled"};
        face.brows.shape = std::string(kShapes.at(random.pick(kShapes.size())));
    }
    face.brows.thickness = static_cast<float>(rounded(random.between(0.3F, 0.8F), 100.0));
    face.asymmetry = wish.asymmetry.value_or(
        style == "realistic" ? static_cast<float>(rounded(random.between(0.0F, 0.3F), 100.0))
                             : 0.0F);
    face.seed = static_cast<std::uint32_t>(random.next() & 0xFFFFU);
    for (const std::string& kind : wish.marks) {
        face.marks.push_back(mark_for(kind, random));
    }
    return face;
}

json::Value face_json(const world::CharacterFace& face, std::string_view name) {
    json::Value out;
    out["format"] = 1;
    out["name"] = name;
    if (face.head == "standard") {
        out["head"] = "standard";
    }
    if (face.style != "realistic") {
        out["style"] = face.style;
    }
    if (face.head == "standard") {
        json::Value identity = json::Object{};
        for (const auto& [mode, weight] : face.identity) {
            if (weight != 0.0F) {
                identity[mode] = rounded(weight, 100.0);
            }
        }
        if (!identity.as_object().empty()) {
            out["identity"] = std::move(identity);
        }
        json::Value regions = json::Object{};
        for (const auto& [slider, value] : face.regions) {
            if (value != 0.0F) {
                regions[slider] = rounded(value, 1000.0);
            }
        }
        if (!regions.as_object().empty()) {
            out["regions"] = std::move(regions);
        }
    } else {
        json::Value controls = json::Object{};
        for (std::size_t i = 0; i < face.controls.size(); ++i) {
            if (face.controls[i] != 0.0F) {
                controls[world::face_controls()[i].name] = rounded(face.controls[i], 100.0);
            }
        }
        if (!controls.as_object().empty()) {
            out["controls"] = std::move(controls);
        }
    }
    json::Value& brows = out["brows"];
    brows["shape"] = face.brows.shape;
    brows["thickness"] = rounded(face.brows.thickness, 100.0);
    if (face.beard != "none") {
        out["beard"] = face.beard;
    }
    json::Value skin = json::Object{};
    if (face.skin.wrinkles > 0.0F) {
        skin["wrinkles"] = rounded(face.skin.wrinkles, 100.0);
    }
    if (face.skin.blotches >= 0.0F) {
        skin["blotches"] = rounded(face.skin.blotches, 100.0);
    }
    if (!skin.as_object().empty()) {
        out["skin"] = std::move(skin);
    }
    if (face.asymmetry > 0.0F) {
        out["asymmetry"] = rounded(face.asymmetry, 100.0);
        out["seed"] = static_cast<std::int64_t>(face.seed);
    }
    if (!face.marks.empty()) {
        json::Array marks;
        for (const world::FaceMark& mark : face.marks) {
            json::Value item;
            item["kind"] = mark.kind;
            item["at"] = mark.at;
            if (mark.offset.x != 0.0F || mark.offset.y != 0.0F) {
                item["offset"] =
                    json::Array{rounded(mark.offset.x, 100.0), rounded(mark.offset.y, 100.0)};
            }
            if (mark.length > 0.0F) {
                item["length"] = rounded(mark.length, 100.0);
            }
            if (mark.angle != 0.0F) {
                item["angle"] = rounded(mark.angle, 1.0);
            }
            if (mark.amount != 1.0F) {
                item["amount"] = rounded(mark.amount, 100.0);
            }
            if (mark.age > 0.0F) {
                item["age"] = rounded(mark.age, 100.0);
            }
            if (!mark.pattern.empty()) {
                item["pattern"] = mark.pattern;
            }
            if (mark.mirror) {
                item["mirror"] = true;
            }
            if (mark.seed != 0) {
                item["seed"] = static_cast<std::int64_t>(mark.seed);
            }
            marks.push_back(std::move(item));
        }
        out["marks"] = std::move(marks);
    }
    return out;
}

}

namespace {

std::string slug(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out += c;
        } else if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c - 'A' + 'a');
        } else if (!out.empty() && out.back() != '_') {
            out += '_';
        }
    }
    while (out.ends_with('_')) {
        out.pop_back();
    }
    return out.empty() ? std::string("face") : out;
}

std::string style_for(const Wish& wish, const json::Value* given,
                      const std::vector<const Rules*>& covering) {
    if (given != nullptr) {
        return given->as_string();
    }
    if (wish.style) {
        return *wish.style;
    }
    for (const Rules* rule : covering) {
        if (!rule->styles.empty()) {
            return rule->styles.front();
        }
    }
    return "realistic";
}

Wish allowed_by(const Wish& wish, const std::vector<const Rules*>& covering) {
    Wish allowed = wish;
    std::erase_if(allowed.marks, [&](const std::string& kind) {
        return std::ranges::any_of(covering, [&](const Rules* rule) {
            return rule->marks && std::ranges::find(*rule->marks, kind) == rule->marks->end();
        });
    });
    for (const Rules* rule : covering) {
        if (rule->max_marks && static_cast<std::int64_t>(allowed.marks.size()) > *rule->max_marks) {
            allowed.marks.resize(
                static_cast<std::size_t>(std::max<std::int64_t>(0, *rule->max_marks)));
        }
    }
    return allowed;
}

Reply face_generate(Session& session, const json::Value& params) {
    const std::string& name = params.find("name")->as_string();
    std::string out = "faces/" + slug(name) + std::string(world::kFaceSuffix);
    if (const json::Value* given = params.find("out"); given != nullptr) {
        out = given->as_string();
    }
    if (!world::is_face_path(out)) {
        return param_error(code::kInvalidParams, "/out",
                           quoted(out) + " must end in " + std::string(world::kFaceSuffix));
    }
    std::map<std::string, float, std::less<>> fixed;
    if (const json::Value* controls = params.find("controls"); controls != nullptr) {
        for (const auto& [control, value] : controls->as_object()) {
            if (!world::face_control_index(control)) {
                return param_error(code::kInvalidParams, "/controls/" + control,
                                   unknown_control_message(control));
            }
            fixed[control] = static_cast<float>(value.as_double());
        }
    }
    const std::string brief =
        params.find("brief") != nullptr ? params.find("brief")->as_string() : std::string();
    const Wish wish = read_brief(brief);
    auto files = face_files(session);
    if (!files) {
        return Reply::failure(files.error());
    }
    auto rules = load_rules(session);
    if (!rules) {
        return Reply::failure(rules.error());
    }
    const std::vector<const Rules*> covering = rules_for(rules.value().rules, out);
    const std::string style = style_for(wish, params.find("style"), covering);
    const Wish allowed = allowed_by(wish, covering);
    std::vector<std::string> files_but_out;
    for (const std::string& path : files.value()) {
        if (path != out) {
            files_but_out.push_back(path);
        }
    }
    const Cast cast = read_cast(session, files_but_out);
    const Asked asks = asked(covering);
    const std::string head_kind = params.find("head") != nullptr ? params.find("head")->as_string()
                                                                 : std::string("procedural");
    const bool use_standard = head_kind == "standard";
    std::shared_ptr<const scene3d::FaceBase> base;
    std::map<std::string, float, std::less<>> brief_sigmas;
    if (use_standard) {
        auto ensured = ensure_face_base(session);
        if (!ensured) {
            return Reply::failure(ensured.error());
        }
        base = std::move(ensured).value();
        brief_sigmas = standard_brief_sigmas(brief, allowed);
    }
    const world::FileReader read = reader_of(session);
    const std::uint64_t seed = params.find("seed") != nullptr
                                   ? static_cast<std::uint64_t>(params.find("seed")->as_int())
                                   : 0U;
    const std::int64_t count =
        params.find("candidates") != nullptr ? params.find("candidates")->as_int() : 12;
    Random random{hash_text(name) ^ hash_text(brief) ^ (seed * 0x9e3779b97f4a7c15ULL)};
    world::CharacterFace best;
    bool have_best = false;
    real_t best_score = -1.0F;
    std::size_t best_nearest = 0;
    Apart best_apart;
    for (std::int64_t k = 0; k < count; ++k) {
        world::CharacterFace face =
            use_standard ? standard_candidate(*base, allowed, brief_sigmas, style, random, fixed)
                         : candidate(allowed, covering, style, random, fixed);
        auto measured = measure(session, face, read);
        if (!measured) {
            return Reply::failure(measured.error());
        }
        const Measures& measures = measured.value();
        real_t score = cast.faces.empty() ? 0.0F : 1e9F;
        std::size_t nearest = 0;
        Apart nearest_apart;
        for (std::size_t o = 0; o < cast.faces.size(); ++o) {
            const Apart gap = apart(measures, cast.faces[o].measures);
            real_t s = gap.shape / asks.shape;
            if (asks.profile > 0.0F) {
                s = std::min(s, gap.profile / asks.profile);
            }
            if (s < score) {
                score = s;
                nearest = o;
                nearest_apart = gap;
            }
        }
        if (score > best_score && (best_score < 1.0F || !have_best)) {
            best_score = score;
            best = std::move(face);
            have_best = true;
            best_nearest = nearest;
            best_apart = nearest_apart;
        }
    }
    if (!have_best) {
        return Reply::failure(code::kInternalError, "no candidate was made");
    }
    auto before = session.read_project_file(out);
    if (!before) {
        return Reply::failure(before.error());
    }
    std::string after = json::write(face_json(best, name));
    if (before.value() != after) {
        if (auto staged = session.stage_file(out, after); !staged) {
            return Reply::failure(staged.error());
        }
        session.add_undo_file(out, std::move(before).value(), std::move(after));
    }
    json::Value result;
    result["out"] = out;
    if (best.head == "standard") {
        result["head"] = best.head;
    }
    result["style"] = best.style;
    if (!wish.understood.empty()) {
        result["understood"] = text_list(wish.understood);
    }
    if (!wish.ignored.empty()) {
        result["ignored"] = text_list(wish.ignored);
    }
    if (allowed.marks.size() < wish.marks.size()) {
        result["marks_left_out"] =
            static_cast<std::int64_t>(wish.marks.size() - allowed.marks.size());
    }
    if (!cast.faces.empty()) {
        json::Value nearest;
        nearest["path"] = cast.faces[best_nearest].path;
        nearest["shape"] = rounded(best_apart.shape, 100.0);
        nearest["profile"] = rounded(best_apart.profile, 100.0);
        result["nearest"] = std::move(nearest);
        if (best_score < 1.0F) {
            result["warning"] = "no candidate was as different from " +
                                cast.faces[best_nearest].path +
                                " as the rules ask; try another seed or more candidates";
        }
    }
    return Reply::success(std::move(result));
}

std::array<float, 16> multiply_mat4(const std::array<float, 16>& a,
                                    const std::array<float, 16>& b) {
    std::array<float, 16> out{};
    for (std::size_t col = 0; col < 4U; ++col) {
        for (std::size_t row = 0; row < 4U; ++row) {
            float sum = 0.0F;
            for (std::size_t k = 0; k < 4U; ++k) {
                sum += a[(k * 4U) + row] * b[(col * 4U) + k];
            }
            out[(col * 4U) + row] = sum;
        }
    }
    return out;
}

bool capture_stage_camera(const Session& stage, Vec2 viewport, std::array<float, 16>& vp) {
    const entt::entity cam = stage.world().find("camera");
    if (cam == entt::null) {
        return false;
    }
    const auto* lens = stage.world().ecs().try_get<world::Camera3D>(cam);
    const auto* xf = stage.world().ecs().try_get<world::Transform3D>(cam);
    if (lens == nullptr || xf == nullptr) {
        return false;
    }
    const float aspect =
        viewport.y > static_cast<real_t>(0) ? static_cast<float>(viewport.x / viewport.y) : 1.0F;
    const scene3d::CameraView cv = scene3d::camera_view(*lens, world::affine(*xf), aspect);
    vp = multiply_mat4(cv.projection, cv.view);
    return true;
}

Reply face_portrait(Session& session, const json::Value& params) {
    const std::string& path = params.find("face")->as_string();
    const bool face_file = world::is_face_path(path);
    if (!face_file && !world::is_character_path(path)) {
        return param_error(code::kInvalidParams, "/face",
                           quoted(path) + " is neither a .face.json nor a .character.json file");
    }
    const world::FileReader read = reader_of(session);
    auto text = read(path);
    if (!text) {
        return param_error(code::kNotFound, "/face", text.error().message);
    }
    std::string recipe_path = path;
    std::string recipe_text = text.value();
    auto input_doc = json::parse(text.value());
    if (!input_doc) {
        return param_error(code::kInvalidParams, "/face", input_doc.error().message);
    }
    world::CharacterFace resolved_face;
    if (face_file) {
        if (const auto problems = world::validate_face(input_doc.value()); !problems.empty()) {
            return param_error(code::kInvalidParams, "/face",
                               quoted(path) + problems.front().path + ": " +
                                   problems.front().message);
        }
        auto parsed = world::parse_face(input_doc.value(), read);
        if (!parsed) {
            return param_error(code::kInvalidParams, "/face", parsed.error().message);
        }
        resolved_face = std::move(parsed).value();
    } else {
        if (const auto problems = world::validate_character(input_doc.value()); !problems.empty()) {
            return param_error(code::kInvalidParams, "/face",
                               quoted(path) + problems.front().path + ": " +
                                   problems.front().message);
        }
        auto parsed = world::parse_character(input_doc.value(), read);
        if (!parsed) {
            return param_error(code::kInvalidParams, "/face", parsed.error().message);
        }
        resolved_face = std::move(parsed.value().face);
    }
    std::shared_ptr<const scene3d::FaceBase> standard_base;
    if (resolved_face.head == "standard") {
        auto ensured = ensure_face_base(session);
        if (!ensured) {
            return Reply::failure(code::kPlatformFailure, ensured.error().message);
        }
        standard_base = std::move(ensured).value();
    } else if (face_file) {
        json::Value recipe;
        recipe["format"] = 1;
        recipe["name"] = "Portrait";
        recipe["face"]["from"] = path;
        recipe["hair"]["style"] = "none";
        recipe["clothing"] =
            json::Array{json::Object{{"kind", "shirt"}, {"color", json::Array{0.3, 0.32, 0.36}}}};
        recipe_text = json::write(recipe);
        recipe_path = ".slash/portrait/" + slug(path) + std::string(world::kCharacterSuffix);
    }
    std::vector<std::pair<std::string, float>> expressions;
    if (const json::Value* given = params.find("expressions"); given != nullptr) {
        for (const auto& [shape, weight] : given->as_object()) {
            if (!world::face_expression_index(shape)) {
                std::string message = quoted(shape) + " isn't one of ARKit's expression shapes";
                if (const std::string_view hint =
                        closest_match(shape, world::face_expression_names());
                    !hint.empty()) {
                    message += "; did you mean " + quoted(hint) + "?";
                }
                return param_error(code::kInvalidParams, "/expressions/" + shape, message);
            }
            expressions.emplace_back(shape, static_cast<float>(weight.as_double()));
        }
    }
    std::array<std::uint32_t, 2> size{256, 256};
    if (const json::Value* given = params.find("size"); given != nullptr) {
        size = {static_cast<std::uint32_t>(given->as_array()[0].as_int()),
                static_cast<std::uint32_t>(given->as_array()[1].as_int())};
    }
    Vec4 background{0.22F, 0.23F, 0.26F, 1.0F};
    if (const json::Value* given = params.find("background"); given != nullptr) {
        const json::Array& c = given->as_array();
        background = {static_cast<float>(c[0].as_double()), static_cast<float>(c[1].as_double()),
                      static_cast<float>(c[2].as_double()), 1.0F};
    }
    const std::string view =
        params.find("view") != nullptr ? params.find("view")->as_string() : "three_quarter";
    std::string out = "portraits/" + slug(path.substr(path.rfind('/') + 1)) + ".png";
    if (const json::Value* given = params.find("out"); given != nullptr) {
        out = given->as_string();
    }
    if (!out.ends_with(".png")) {
        return param_error(code::kInvalidParams, "/out", quoted(out) + " must end in .png");
    }
    auto full = session.resolve_path(out);
    if (!full) {
        return param_error(code::kInvalidParams, "/out", full.error().message);
    }
    const Vec2 viewport{static_cast<real_t>(size[0]), static_cast<real_t>(size[1])};
    if (standard_base != nullptr) {
        if (view == "cutout") {
            return param_error(code::kInvalidParams, "/view",
                               "cutout view is not supported for standard heads yet");
        }
        const scene3d::ModelReader model_read = [&](std::string_view p) -> Result<std::string> {
            return read(p);
        };
        auto built_head = scene3d::build_standard_head(*standard_base, resolved_face, model_read);
        if (!built_head) {
            return param_error(code::kInvalidParams, "/face", built_head.error().message);
        }
        const scene3d::Model model = std::move(built_head.value().model);
        const std::string model_path = ".slash/portrait/" + slug(path) + ".glb";
        auto glb = scene3d::write_glb(
            model, model_path, [](std::string_view /*p*/) -> Result<std::string> {
                return make_error(ErrorCode::NotFound, "no external file");
            });
        if (!glb) {
            return Reply::failure(glb.error());
        }
        const scene3d::Bounds box = scene3d::bounds(model);
        const Vec3 center{(box.min.x + box.max.x) * static_cast<real_t>(0.5F),
                          (box.min.y + box.max.y) * static_cast<real_t>(0.5F),
                          (box.min.z + box.max.z) * static_cast<real_t>(0.5F)};
        const Vec3 half{(box.max.x - box.min.x) * static_cast<real_t>(0.5F),
                        (box.max.y - box.min.y) * static_cast<real_t>(0.5F),
                        (box.max.z - box.min.z) * static_cast<real_t>(0.5F)};
        float turn = 0.6F;
        if (view == "front") {
            turn = 0.0F;
        } else if (view == "side") {
            turn = kPi / 2.0F;
        }
        const auto build = [&](Session& stage) -> Result<void> {
            return portrait::stage_model_3d(stage,
                                            {.model = model_path,
                                             .center = center,
                                             .half_extents = half,
                                             .turn = turn,
                                             .expressions = expressions,
                                             .background = background},
                                            viewport);
        };
        portrait::Files files;
        files[model_path] = std::move(glb).value();
        auto image = portrait::draw(session, files, build, viewport);
        if (!image) {
            return Reply::failure(image.error());
        }
        auto png = render::encode_png(image.value());
        if (!png) {
            return Reply::failure(png.error());
        }
        if (auto written = session.write_file(full.value(), png.value()); !written) {
            return Reply::failure(written.error());
        }
        json::Value result;
        result["out"] = out;
        result["width"] = static_cast<std::int64_t>(image.value().width);
        result["height"] = static_cast<std::int64_t>(image.value().height);
        result["head"] = "standard";
        result["base_key"] = standard_base->key;
        return Reply::success(std::move(result));
    }
    auto doc = json::parse(recipe_text);
    if (!doc) {
        return param_error(code::kInvalidParams, "/face", doc.error().message);
    }
    const world::FileReader staged_read = [&](std::string_view name) -> Result<std::string> {
        if (name == recipe_path) {
            return recipe_text;
        }
        return read(name);
    };
    auto recipe = world::parse_character(doc.value(), staged_read);
    if (!recipe) {
        return param_error(code::kInvalidParams, "/face", recipe.error().message);
    }
    const world::HeadShape head = world::character_head(world::character_measures(recipe.value()));
    const auto build = [&](Session& stage) -> Result<void> {
        if (view == "cutout") {
            const real_t ppm = (viewport.y * 0.7F) / (head.radii.y * 2.0F);
            return portrait::stage_2d(stage, recipe_path, static_cast<float>(ppm), false,
                                      expressions, background, viewport,
                                      {head.center.z, head.center.y});
        }
        float turn = 0.6F;
        if (view == "front") {
            turn = 0.0F;
        } else if (view == "side") {
            turn = kPi / 2.0F;
        }
        return portrait::stage_3d(stage,
                                  {.recipe = recipe_path,
                                   .turn = turn,
                                   .framing = portrait::Framing::Head,
                                   .expressions = expressions,
                                   .background = background},
                                  viewport);
    };
    auto image = portrait::draw(session, recipe_path,
                                face_file ? std::optional<std::string>(recipe_text) : std::nullopt,
                                build, viewport);
    if (!image) {
        return Reply::failure(image.error());
    }
    auto png = render::encode_png(image.value());
    if (!png) {
        return Reply::failure(png.error());
    }
    if (auto written = session.write_file(full.value(), png.value()); !written) {
        return Reply::failure(written.error());
    }
    json::Value result;
    result["out"] = out;
    result["width"] = static_cast<std::int64_t>(image.value().width);
    result["height"] = static_cast<std::int64_t>(image.value().height);
    return Reply::success(std::move(result));
}

Reply face_inspect(Session& session, const json::Value& params) {
    const std::string& path = params.find("face")->as_string();
    const bool face_file = world::is_face_path(path);
    const bool char_file = world::is_character_path(path);
    if (!face_file && !char_file) {
        return param_error(code::kInvalidParams, "/face",
                           quoted(path) + " must end in .face.json or .character.json");
    }
    const world::FileReader read = [&](std::string_view p) -> Result<std::string> {
        auto resolved = session.resolve_path(p);
        if (!resolved) {
            return resolved.error();
        }
        return platform::read_file(resolved.value());
    };
    auto text = read(path);
    if (!text) {
        return param_error(code::kNotFound, "/face", text.error().message);
    }
    auto doc = json::parse(text.value());
    if (!doc) {
        return param_error(code::kInvalidParams, "/face", doc.error().message);
    }

    world::CharacterFace face;
    if (face_file) {
        if (const auto problems = world::validate_face(doc.value()); !problems.empty()) {
            return param_error(code::kInvalidParams, "/face",
                               quoted(path) + problems.front().path + ": " +
                                   problems.front().message);
        }
        auto parsed = world::parse_face(doc.value(), read);
        if (!parsed) {
            return param_error(code::kInvalidParams, "/face", parsed.error().message);
        }
        face = std::move(parsed).value();
    } else {
        if (const auto problems = world::validate_character(doc.value()); !problems.empty()) {
            return param_error(code::kInvalidParams, "/face",
                               quoted(path) + problems.front().path + ": " +
                                   problems.front().message);
        }
        auto parsed = world::parse_character(doc.value(), read);
        if (!parsed) {
            return param_error(code::kInvalidParams, "/face", parsed.error().message);
        }
        face = std::move(parsed.value().face);
    }

    if (face.head != "standard") {
        json::Value result = json::Object{};
        result["head"] = "procedural";
        result["style"] = face.style;
        json::Value controls = json::Object{};
        const auto& all_controls = world::face_controls();
        for (std::size_t i = 0; i < all_controls.size(); ++i) {
            const float v = face.control(i);
            if (v != 0.0F) {
                controls[std::string(all_controls[i].name)] = static_cast<double>(v);
            }
        }
        result["controls"] = std::move(controls);
        result["asymmetry"] = static_cast<double>(face.asymmetry);
        result["seed"] = static_cast<std::int64_t>(face.seed);
        return Reply::success(std::move(result));
    }

    const auto& slider_defs = world::face_sliders();
    std::vector<std::string_view> slider_names;
    slider_names.reserve(slider_defs.size());
    for (const world::FaceSliderDef& def : slider_defs) {
        slider_names.push_back(def.name);
    }

    std::vector<std::size_t> requested_sliders;
    bool has_explicit_sliders = false;
    if (const json::Value* given = params.find("sliders"); given != nullptr) {
        has_explicit_sliders = true;
        const auto& arr = given->as_array();
        for (std::size_t i = 0; i < arr.size(); ++i) {
            const std::string& sname = arr[i].as_string();
            if (const auto idx = world::face_slider_index(sname)) {
                requested_sliders.push_back(*idx);
            } else {
                const auto targets = world::face_slider_alias_targets(sname);
                if (!targets.empty()) {
                    for (const std::string_view t : targets) {
                        if (const auto tidx = world::face_slider_index(t)) {
                            requested_sliders.push_back(*tidx);
                        }
                    }
                } else {
                    std::string msg = quoted(sname) + " is not a known region slider";
                    if (const std::string_view hint = closest_match(sname, slider_names);
                        !hint.empty()) {
                        msg += "; did you mean " + std::string(hint) + "?";
                    }
                    return param_error(code::kInvalidParams, "/sliders/" + std::to_string(i), msg);
                }
            }
        }
    }

    auto ensured = ensure_face_base(session);
    if (!ensured) {
        return Reply::failure(code::kPlatformFailure, ensured.error().message);
    }
    const auto& base = *ensured.value();
    const scene3d::ModelReader model_read = [&](std::string_view p) -> Result<std::string> {
        return read(p);
    };
    auto built = scene3d::build_standard_head(base, face, model_read);
    if (!built) {
        return param_error(code::kInvalidParams, "/face", built.error().message);
    }

    const std::vector<Vec3> rest_pos = scene3d::base_rest_positions(base);
    const std::vector<double> mean = scene3d::measure_face(base, rest_pos);
    const auto& base_sliders = base.region_sliders;

    std::set<std::size_t> to_report;
    if (has_explicit_sliders) {
        to_report.insert(requested_sliders.begin(), requested_sliders.end());
    } else {
        for (const auto& [rname, rval] : face.regions) {
            (void)rval;
            if (const auto idx = world::face_slider_index(rname)) {
                to_report.insert(*idx);
            } else {
                for (const std::string_view t : world::face_slider_alias_targets(rname)) {
                    if (const auto tidx = world::face_slider_index(t)) {
                        to_report.insert(*tidx);
                    }
                }
            }
        }
        for (std::size_t i = 0; i < slider_defs.size() && i < base_sliders.size(); ++i) {
            if (base_sliders[i].sigma > 0.0 &&
                std::abs(built.value().measures[i] - mean[i]) > 3.0 * base_sliders[i].sigma) {
                to_report.insert(i);
            }
        }
    }

    json::Value measures = json::Object{};
    for (const std::size_t idx : to_report) {
        json::Value entry = json::Object{};
        entry["value"] = built.value().measures[idx];
        entry["unit"] = std::string(slider_defs[idx].unit);
        const double sig = idx < base_sliders.size() ? base_sliders[idx].sigma : 0.0;
        const double safe = idx < base_sliders.size() ? base_sliders[idx].safe_limit : 0.0;
        if (sig > 0.0) {
            entry["range"] = json::Array{mean[idx] - (3.0 * sig), mean[idx] + (3.0 * sig)};
            entry["safe_range"] = json::Array{mean[idx] - safe, mean[idx] + safe};
        } else {
            entry["range"] = json::Array{mean[idx], mean[idx]};
            entry["safe_range"] = json::Array{mean[idx], mean[idx]};
            entry["unavailable"] = true;
        }
        measures[std::string(slider_defs[idx].name)] = std::move(entry);
    }

    json::Array drags;
    for (const scene3d::DragResult& dr : built.value().drags) {
        json::Value item = json::Object{};
        item["landmark"] = dr.landmark;
        item["target_mm"] = json::Array{static_cast<double>(to_float(dr.target_mm.x)),
                                        static_cast<double>(to_float(dr.target_mm.y)),
                                        static_cast<double>(to_float(dr.target_mm.z))};
        item["remaining_mm"] = dr.remaining_mm;
        drags.push_back(std::move(item));
    }

    json::Value identity = json::Object{};
    for (std::size_t m = 0; m < built.value().weights.size(); ++m) {
        if (std::abs(built.value().weights[m]) > 1e-9) {
            std::string mname;
            if (m < built.value().mode_names.size()) {
                mname = built.value().mode_names[m];
            } else if (m < base.identity.size()) {
                mname = base.identity[m].name;
            } else {
                continue;
            }
            identity[mname] = built.value().weights[m];
        }
    }

    json::Array warnings;
    for (const scene3d::FaceWarning& w : built.value().warnings) {
        json::Value item = json::Object{};
        item["pointer"] = w.pointer;
        item["message"] = w.message;
        if (w.sigmas > 0.0) {
            item["sigmas"] = w.sigmas;
        }
        warnings.push_back(std::move(item));
    }

    json::Value result = json::Object{};
    result["head"] = "standard";
    result["measures"] = std::move(measures);
    result["drags"] = std::move(drags);
    result["identity"] = std::move(identity);
    result["warnings"] = std::move(warnings);
    result["out_of_space_mm"] = built.value().out_of_space_mm;

    if (const json::Value* want_lm = params.find("landmarks");
        want_lm != nullptr && want_lm->as_bool()) {
        json::Value lms = json::Object{};
        const auto& lm_names = world::standard_landmark_names();
        for (std::size_t i = 0; i < lm_names.size() && i < base.landmarks.size(); ++i) {
            const std::uint32_t v = base.landmarks[i];
            if (v < built.value().rest.size()) {
                const Vec3& p = built.value().rest[v];
                lms[std::string(lm_names[i])] =
                    json::Array{static_cast<double>(to_float(p.x)) * 1000.0,
                                static_cast<double>(to_float(p.y)) * 1000.0,
                                static_cast<double>(to_float(p.z)) * 1000.0};
            }
        }
        result["landmarks"] = std::move(lms);
    }

    return Reply::success(std::move(result));
}

}

json::Array text_list(const std::vector<std::string>& items) {
    json::Array out;
    for (const std::string& item : items) {
        out.emplace_back(item);
    }
    return out;
}

Result<json::Value> wish_face_json(Session& session, const Wish& wish, std::string_view path,
                                   std::uint64_t random_seed) {
    auto rules = load_rules(session);
    if (!rules) {
        return rules.error();
    }
    const std::vector<const Rules*> covering = rules_for(rules.value().rules, path);
    const std::string style = style_for(wish, nullptr, covering);
    const Wish allowed = allowed_by(wish, covering);
    Random random{random_seed};
    const world::CharacterFace face = candidate(allowed, covering, style, random, {});
    json::Value out = face_json(face, "");
    out.as_object().erase("format");
    out.as_object().erase("name");
    out["style"] = style;
    if (allowed.beard) {
        out["beard"] = *allowed.beard;
    }
    if (allowed.wrinkles) {
        out["skin"]["wrinkles"] = rounded(face.skin.wrinkles, 100.0);
    }
    if (allowed.blotches) {
        out["skin"]["blotches"] = rounded(face.skin.blotches, 100.0);
    }
    if (allowed.asymmetry) {
        out["asymmetry"] = rounded(face.asymmetry, 100.0);
    }
    if (allowed.brows) {
        out["brows"]["shape"] = *allowed.brows;
    }
    return out;
}

Reply face_fit(Session& session, const json::Value& params) {
    const std::string& scan_path = params.find("scan")->as_string();
    const std::string& name = params.find("name")->as_string();
    const std::string stem = slug(name);
    if (stem.empty()) {
        return param_error(code::kInvalidParams, "/name",
                           "name must contain at least one letter or digit");
    }

    int shape_rounds = 8;
    int refine_rounds = 6;
    if (const json::Value* rounds = params.find("rounds");
        rounds != nullptr && rounds->is_object()) {
        if (const json::Value* sr = rounds->find("shape"); sr != nullptr) {
            shape_rounds = static_cast<int>(sr->as_int());
        }
        if (const json::Value* rr = rounds->find("refine"); rr != nullptr) {
            refine_rounds = static_cast<int>(rr->as_int());
        }
    }

    scene3d::FaceBakeOptions bake_opts;
    bake_opts.size = 2048;
    bake_opts.delight = true;
    if (const json::Value* sz = params.find("size"); sz != nullptr) {
        bake_opts.size = static_cast<int>(sz->as_int());
    }
    if (bake_opts.size < 16 || bake_opts.size > 8192 ||
        (bake_opts.size & (bake_opts.size - 1)) != 0) {
        return param_error(code::kInvalidParams, "/size",
                           "size must be a power of two between 16 and 8192");
    }
    if (const json::Value* dl = params.find("delight"); dl != nullptr) {
        bake_opts.delight = dl->as_bool();
    }

    const auto& lm_names = world::standard_landmark_names();
    std::vector<std::pair<std::string, Vec3>> given_lms;
    if (const json::Value* lms = params.find("landmarks"); lms != nullptr && lms->is_object()) {
        for (const auto& [k, v] : lms->as_object()) {
            if (std::ranges::find(lm_names, k) == lm_names.end()) {
                std::string_view hint = closest_match(k, lm_names);
                if (hint.empty() && k.starts_with("nose_tip")) {
                    hint = "nose_bridge_3";
                }
                std::string msg = "unknown landmark " + quoted(k);
                if (!hint.empty()) {
                    msg += "; did you mean " + std::string(hint) + "?";
                }
                return param_error(code::kInvalidParams, "/landmarks/" + k, msg);
            }
            const auto& arr = v.as_array();
            given_lms.emplace_back(k, Vec3{static_cast<real_t>(arr[0].as_double()),
                                           static_cast<real_t>(arr[1].as_double()),
                                           static_cast<real_t>(arr[2].as_double())});
        }
    }

    const world::FileReader reader = reader_of(session);
    auto scan_bytes = reader(scan_path);
    if (!scan_bytes) {
        return Reply::failure(scan_bytes.error());
    }
    auto loaded_scan = scene3d::load_model(scan_bytes.value(), scan_path, reader);
    if (!loaded_scan) {
        return Reply::failure(loaded_scan.error());
    }
    auto prepared = scene3d::prepare_scan(loaded_scan.value(), reader);
    if (!prepared) {
        return Reply::failure(prepared.error());
    }

    scene3d::ScanMaps scan_maps;
    bool scale_from_normal = false;
    bool scale_explicit = false;
    if (const json::Value* maps = params.find("maps"); maps != nullptr && maps->is_object()) {
        const auto load_rgba = [&](std::string_view field, render::Image& dst) -> Result<void> {
            const json::Value* f = maps->find(field);
            if (f == nullptr || !f->is_string() || f->as_string().empty()) {
                return {};
            }
            auto bytes = reader(f->as_string());
            if (!bytes) {
                return bytes.error();
            }
            auto img = render::decode_image(bytes.value());
            if (!img) {
                return img.error();
            }
            if (auto ensured = render::ensure_pixels(img.value()); !ensured) {
                return ensured.error();
            }
            dst = std::move(img).value();
            return {};
        };
        if (auto r = load_rgba("albedo", scan_maps.albedo); !r) {
            return Reply::failure(r.error());
        }
        if (auto r = load_rgba("specular", scan_maps.specular); !r) {
            return Reply::failure(r.error());
        }
        if (auto r = load_rgba("normal", scan_maps.normal); !r) {
            return Reply::failure(r.error());
        }
        if (const json::Value* disp = maps->find("displacement");
            disp != nullptr && disp->is_string() && !disp->as_string().empty()) {
            auto bytes = reader(disp->as_string());
            if (!bytes) {
                return Reply::failure(bytes.error());
            }
            if (auto g16 = render::decode_gray16(bytes.value()); g16) {
                scan_maps.displacement_16 = std::move(g16).value();
            } else {
                auto img = render::decode_image(bytes.value());
                if (!img) {
                    return Reply::failure(img.error());
                }
                if (auto ensured = render::ensure_pixels(img.value()); !ensured) {
                    return Reply::failure(ensured.error());
                }
                scan_maps.displacement = std::move(img).value();
            }
        }
        if (const json::Value* sc = maps->find("displacement_scale_mm"); sc != nullptr) {
            if (sc->is_string()) {
                if (sc->as_string() != "from_normal_map") {
                    return param_error(code::kInvalidParams, "/maps/displacement_scale_mm",
                                       "expected positive number or \"from_normal_map\"");
                }
                scale_from_normal = true;
            } else if (sc->is_number()) {
                const double mm = sc->as_double();
                if (!(mm > 0.0) || !std::isfinite(mm)) {
                    return param_error(code::kInvalidParams, "/maps/displacement_scale_mm",
                                       "displacement_scale_mm must be positive");
                }
                scan_maps.displacement_scale_m = mm * 0.001;
                scale_explicit = true;
            }
        }
    }
    if (scan_maps.albedo.pixels.empty() && !loaded_scan.value().images.empty()) {
        int albedo_idx = -1;
        for (const scene3d::ModelMaterial& mat : loaded_scan.value().materials) {
            if (mat.albedo_image >= 0 &&
                static_cast<std::size_t>(mat.albedo_image) < loaded_scan.value().images.size()) {
                albedo_idx = mat.albedo_image;
                break;
            }
        }
        if (albedo_idx < 0 && loaded_scan.value().materials.empty()) {
            albedo_idx = 0;
        }
        if (albedo_idx >= 0) {
            render::Image embedded =
                loaded_scan.value().images[static_cast<std::size_t>(albedo_idx)].image;
            if (render::ensure_pixels(embedded).ok()) {
                scan_maps.albedo = std::move(embedded);
            }
        }
    }

    auto base_res = ensure_face_base(session);
    if (!base_res) {
        return Reply::failure(base_res.error());
    }
    const scene3d::FaceBase& base = *base_res.value();

    auto aligned = scene3d::align_scan(base, prepared.value(), given_lms);
    if (!aligned) {
        return Reply::failure(aligned.error());
    }
    auto shape_fit = scene3d::fit_shape(base, prepared.value(), aligned.value(), shape_rounds);
    if (!shape_fit) {
        return Reply::failure(shape_fit.error());
    }
    auto refined = scene3d::refine_fit(base, prepared.value(), shape_fit.value(), refine_rounds);
    if (!refined) {
        return Reply::failure(refined.error());
    }

    scene3d::ScanMesh scan_in_base = prepared.value();
    for (std::size_t i = 0; i < scan_in_base.positions.size(); ++i) {
        scan_in_base.positions[i] = shape_fit.value().to_base.apply(scan_in_base.positions[i]);
        if (i < scan_in_base.normals.size()) {
            scan_in_base.normals[i] = shape_fit.value().to_base.rotate(scan_in_base.normals[i]);
        }
    }
    const bool have_disp =
        !scan_maps.displacement_16.values.empty() || !scan_maps.displacement.pixels.empty();
    if (!scale_explicit && have_disp && !scan_maps.normal.pixels.empty()) {
        scale_from_normal = true;
    }
    if (scale_from_normal && have_disp && !scan_maps.normal.pixels.empty()) {
        scan_maps.displacement_scale_m =
            scene3d::estimate_displacement_scale(scan_in_base, scan_maps);
    }

    const scene3d::ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    const std::size_t skin_count = skin.vertices.size();
    std::vector<Vec3> fitted_skin(skin_count);
    for (std::size_t v = 0; v < skin_count; ++v) {
        fitted_skin[v] = {static_cast<real_t>(skin.vertices[v].position[0]),
                          static_cast<real_t>(skin.vertices[v].position[1]),
                          static_cast<real_t>(skin.vertices[v].position[2])};
    }
    const std::size_t mode_count = std::min(shape_fit.value().weights.size(), base.identity.size());
    for (std::size_t m = 0; m < mode_count; ++m) {
        const double w = shape_fit.value().weights[m];
        if (w == 0.0) {
            continue;
        }
        const scene3d::FaceMode& fm = base.identity[m];
        const double ws = w * static_cast<double>(fm.sigma);
        const std::size_t n = std::min(fm.vertices.size(), fm.offsets.size());
        for (std::size_t k = 0; k < n; ++k) {
            const std::uint32_t v = fm.vertices[k];
            if (v < skin_count) {
                fitted_skin[v].x += static_cast<real_t>(static_cast<double>(fm.offsets[k].x) * ws);
                fitted_skin[v].y += static_cast<real_t>(static_cast<double>(fm.offsets[k].y) * ws);
                fitted_skin[v].z += static_cast<real_t>(static_cast<double>(fm.offsets[k].z) * ws);
            }
        }
    }
    std::size_t out_of_space_vertices = 0;
    for (std::size_t v = 0; v < skin_count; ++v) {
        const Vec3 off = refined.value().offsets[v];
        const double len = std::sqrt((static_cast<double>(off.x) * static_cast<double>(off.x)) +
                                     (static_cast<double>(off.y) * static_cast<double>(off.y)) +
                                     (static_cast<double>(off.z) * static_cast<double>(off.z)));
        if (len > 1e-5) {
            ++out_of_space_vertices;
        }
        fitted_skin[v].x += off.x;
        fitted_skin[v].y += off.y;
        fitted_skin[v].z += off.z;
    }

    auto baked =
        scene3d::bake_face_maps(base, fitted_skin, scan_in_base, scan_maps, bake_opts, nullptr);
    if (!baked) {
        return Reply::failure(baked.error());
    }

    scene3d::ScanMesh eval_scan = scan_in_base;
    if (have_disp && scan_maps.displacement_scale_m > 0.0 &&
        eval_scan.uvs.size() == eval_scan.positions.size()) {
        const int levels = (eval_scan.indices.size() / 3U) > 60000U ? 1 : 2;
        auto sub = !scan_maps.displacement_16.values.empty()
                       ? scene3d::displace_scan(eval_scan, scan_maps.displacement_16,
                                                scan_maps.displacement_scale_m,
                                                scan_maps.displacement_mid, levels)
                       : scene3d::displace_scan(eval_scan, scan_maps.displacement,
                                                scan_maps.displacement_scale_m,
                                                scan_maps.displacement_mid, levels);
        if (!sub) {
            return Reply::failure(sub.error());
        }
        eval_scan = std::move(sub).value();
    }
    const scene3d::SurfaceTree eval_tree(eval_scan.positions, eval_scan.indices);
    std::vector<std::uint8_t> unfitted_mask(skin_count, 0);
    for (const std::uint32_t u : refined.value().unfitted) {
        if (u < skin_count) {
            unfitted_mask[u] = 1;
        }
    }
    std::vector<double> dists_mm;
    dists_mm.reserve(skin_count);
    std::size_t within_1mm_count = 0;
    for (std::size_t v = 0; v < skin_count; ++v) {
        if (unfitted_mask[v] != 0) {
            continue;
        }
        const auto hit = eval_tree.closest(fitted_skin[v]);
        if (!hit) {
            continue;
        }
        const double d_mm = hit->distance * 1000.0;
        dists_mm.push_back(d_mm);
        if (d_mm <= 1.0) {
            ++within_1mm_count;
        }
    }
    std::sort(dists_mm.begin(), dists_mm.end());
    double mean_mm = 0.0;
    double p95_mm = 0.0;
    double max_mm = 0.0;
    double within_1mm = 1.0;
    if (!dists_mm.empty()) {
        mean_mm = ordered_sum(dists_mm) / static_cast<double>(dists_mm.size());
        p95_mm = dists_mm[(dists_mm.size() * 95U) / 100U];
        max_mm = dists_mm.back();
        within_1mm = static_cast<double>(within_1mm_count) / static_cast<double>(dists_mm.size());
    }

    json::Value lm_report = json::Object{};
    for (std::size_t i = 0;
         i < base.landmarks.size() && i < lm_names.size() && i < aligned.value().landmarks.size();
         ++i) {
        const std::uint32_t bv = base.landmarks[i];
        if (bv >= skin_count) {
            continue;
        }
        const Vec3 target = shape_fit.value().to_base.apply(aligned.value().landmarks[i]);
        const double dx = static_cast<double>(fitted_skin[bv].x) - static_cast<double>(target.x);
        const double dy = static_cast<double>(fitted_skin[bv].y) - static_cast<double>(target.y);
        const double dz = static_cast<double>(fitted_skin[bv].z) - static_cast<double>(target.z);
        lm_report[std::string(lm_names[i])] = std::sqrt((dx * dx) + (dy * dy) + (dz * dz)) * 1000.0;
    }

    const std::string face_path = "faces/" + stem + std::string(world::kFaceSuffix);
    const std::string sculpt_path = "faces/" + stem + ".sculpt.glb";
    const std::string albedo_path = "faces/" + stem + ".albedo.png";
    const std::string normal_path = "faces/" + stem + ".normal.png";
    const std::string rough_path = "faces/" + stem + ".roughness.png";
    const std::string disp_path = "faces/" + stem + ".displacement.png";

    scene3d::Model sculpt_model;
    scene3d::ModelMaterial smat;
    smat.name = "sculpt";
    sculpt_model.materials.push_back(std::move(smat));
    scene3d::ModelMesh smesh;
    smesh.name = "sculpt";
    smesh.blend_shapes = {"sculpt"};
    std::size_t v_off = 0;
    for (const scene3d::ModelSurface& src_surf : base.rest.meshes[0].surfaces) {
        scene3d::ModelSurface dst_surf;
        dst_surf.material = 0;
        dst_surf.vertices = src_surf.vertices;
        dst_surf.indices = src_surf.indices;
        scene3d::SurfaceBlendShape target;
        target.positions.resize(src_surf.vertices.size(), {0.0F, 0.0F, 0.0F});
        for (std::size_t i = 0; i < src_surf.vertices.size(); ++i) {
            if (v_off + i < refined.value().offsets.size()) {
                const Vec3 d = refined.value().offsets[v_off + i];
                target.positions[i] = {to_float(d.x), to_float(d.y), to_float(d.z)};
            }
        }
        v_off += src_surf.vertices.size();
        dst_surf.blend_shapes.push_back(std::move(target));
        smesh.surfaces.push_back(std::move(dst_surf));
    }
    sculpt_model.meshes.push_back(std::move(smesh));
    scene3d::ModelNode snode;
    snode.name = "sculpt";
    sculpt_model.nodes.push_back(std::move(snode));
    scene3d::ModelPart spart;
    spart.node = "sculpt";
    spart.mesh = 0;
    spart.node_index = 0;
    sculpt_model.parts.push_back(std::move(spart));

    auto sculpt_glb = scene3d::write_glb(sculpt_model, sculpt_path, reader);
    if (!sculpt_glb) {
        return Reply::failure(sculpt_glb.error());
    }
    auto albedo_png = render::encode_png(baked.value().albedo);
    if (!albedo_png) {
        return Reply::failure(albedo_png.error());
    }
    auto normal_png = render::encode_png(baked.value().normal);
    if (!normal_png) {
        return Reply::failure(normal_png.error());
    }
    auto rough_png = render::encode_png(baked.value().roughness);
    if (!rough_png) {
        return Reply::failure(rough_png.error());
    }
    auto disp_png = render::encode_gray16_png(baked.value().displacement);
    if (!disp_png) {
        return Reply::failure(disp_png.error());
    }

    json::Value identity_obj = json::Object{};
    for (std::size_t m = 0; m < mode_count; ++m) {
        const double w = shape_fit.value().weights[m];
        if (std::abs(w) > 1e-6) {
            identity_obj[base.identity[m].name] = w;
        }
    }
    json::Value face_doc = json::Object{};
    face_doc["format"] = 1;
    face_doc["head"] = "standard";
    face_doc["identity"] = std::move(identity_obj);
    face_doc["sculpt"] = sculpt_path;
    face_doc["maps"] = json::Object{
        {"albedo", albedo_path},
        {"normal", normal_path},
        {"roughness", rough_path},
        {"displacement", disp_path},
    };
    std::string face_text = json::write(face_doc, json::Style::Pretty) + "\n";

    std::vector<std::pair<std::string, std::string>> writes;
    writes.emplace_back(face_path, std::move(face_text));
    writes.emplace_back(sculpt_path, std::move(sculpt_glb).value());
    writes.emplace_back(albedo_path, std::move(albedo_png).value());
    writes.emplace_back(normal_path, std::move(normal_png).value());
    writes.emplace_back(rough_path, std::move(rough_png).value());
    writes.emplace_back(disp_path, std::move(disp_png).value());

    json::Array written_files;
    written_files.reserve(writes.size());
    for (auto& [path, bytes] : writes) {
        json::Value entry = json::Object{};
        entry["path"] = path;
        entry["bytes"] = static_cast<std::int64_t>(bytes.size());
        entry["hash"] = sha256_hex(bytes).substr(0, 12);
        written_files.push_back(std::move(entry));
        auto before = session.read_project_file(path);
        if (!before) {
            return Reply::failure(before.error());
        }
        if (before.value() == bytes) {
            continue;
        }
        if (auto staged = session.stage_file(path, bytes); !staged) {
            return Reply::failure(staged.error());
        }
        session.add_undo_file(path, std::move(before).value(), std::move(bytes));
    }

    json::Value report = json::Object{};
    report["mean_mm"] = mean_mm;
    report["p95_mm"] = p95_mm;
    report["max_mm"] = max_mm;
    report["within_1mm"] = within_1mm;
    report["landmarks"] = std::move(lm_report);
    report["unfitted"] = static_cast<std::int64_t>(refined.value().unfitted.size());
    report["out_of_space_vertices"] = static_cast<std::int64_t>(out_of_space_vertices);

    json::Value result = json::Object{};
    result["face"] = face_path;
    result["files"] = std::move(written_files);
    result["report"] = std::move(report);
    return Reply::success(std::move(result));
}

Reply face_learn(Session& session, const json::Value& params) {
    const json::Array& face_paths = params.find("faces")->as_array();
    if (face_paths.size() < 3U) {
        return param_error(code::kInvalidParams, "/faces",
                           "at least 3 standard face files are required");
    }
    const std::string& name = params.find("name")->as_string();
    const std::string stem = slug(name);
    if (stem.empty()) {
        return param_error(code::kInvalidParams, "/name",
                           "name must contain at least one letter or digit");
    }
    double keep_variance = 0.995;
    if (const json::Value* kv = params.find("keep_variance"); kv != nullptr) {
        keep_variance = kv->as_double();
    }
    int max_modes = 64;
    if (const json::Value* mm = params.find("max_modes"); mm != nullptr) {
        max_modes = static_cast<int>(mm->as_int());
    }
    bool learn_skin = true;
    if (const json::Value* sk = params.find("skin"); sk != nullptr) {
        learn_skin = sk->as_bool();
    }

    auto base_res = ensure_face_base(session);
    if (!base_res) {
        return Reply::failure(base_res.error());
    }
    const scene3d::FaceBase& base = *base_res.value();
    const world::FileReader reader = reader_of(session);

    std::vector<std::vector<Vec3>> fitted_heads;
    fitted_heads.reserve(face_paths.size());
    std::vector<scene3d::SkinStatistics> skin_samples;
    for (std::size_t i = 0; i < face_paths.size(); ++i) {
        const std::string ptr = "/faces/" + std::to_string(i);
        const std::string& fpath = face_paths[i].as_string();
        auto text = reader(fpath);
        if (!text) {
            return param_error(code::kNotFound, ptr, text.error().message);
        }
        auto doc = json::parse(text.value());
        if (!doc) {
            return param_error(code::kInvalidParams, ptr, doc.error().message);
        }
        if (const auto errors = world::validate_face(doc.value()); !errors.empty()) {
            return param_error(code::kInvalidParams, ptr, errors.front().message);
        }
        auto parsed = world::parse_face(doc.value(), reader);
        if (!parsed) {
            return param_error(code::kInvalidParams, ptr, parsed.error().message);
        }
        if (parsed.value().head != "standard") {
            return param_error(code::kInvalidParams, ptr,
                               "face must use head \"standard\", got " +
                                   quoted(parsed.value().head));
        }
        auto built = scene3d::build_standard_head(base, parsed.value(), reader);
        if (!built) {
            return param_error(code::kInvalidParams, ptr, built.error().message);
        }
        if (learn_skin && !parsed.value().maps.albedo.empty() &&
            !parsed.value().maps.roughness.empty() &&
            (!parsed.value().maps.cavity.empty() || !parsed.value().maps.normal.empty())) {
            const auto& bm = built.value().model;
            if (!bm.materials.empty()) {
                const auto& sm = bm.materials[0];
                const int detail_idx =
                    !parsed.value().maps.cavity.empty() ? sm.cavity_image : sm.normal_image;
                if (sm.albedo_image >= 0 && detail_idx >= 0 && sm.roughness_image >= 0 &&
                    static_cast<std::size_t>(sm.albedo_image) < bm.images.size() &&
                    static_cast<std::size_t>(detail_idx) < bm.images.size() &&
                    static_cast<std::size_t>(sm.roughness_image) < bm.images.size()) {
                    scene3d::SkinStatistics st = scene3d::measure_skin(
                        base, built.value(),
                        bm.images[static_cast<std::size_t>(sm.albedo_image)].image,
                        bm.images[static_cast<std::size_t>(detail_idx)].image,
                        bm.images[static_cast<std::size_t>(sm.roughness_image)].image);
                    if (!st.regions.empty()) {
                        skin_samples.push_back(std::move(st));
                    }
                }
            }
        }
        fitted_heads.push_back(std::move(built.value().rest));
    }

    auto learned = scene3d::learn_shape_space(base, fitted_heads, keep_variance, max_modes);
    if (!learned) {
        return param_error(code::kInvalidParams, "/faces", learned.error().message);
    }
    if (learn_skin && !skin_samples.empty()) {
        struct Sum {
            double pore_mm = 0.0;
            double pore_spacing_mm = 0.0;
            double colour_spread = 0.0;
            double cr = 0.0;
            double cg = 0.0;
            double cb = 0.0;
            double gloss = 0.0;
            int n = 0;
        };
        std::map<std::string, Sum> merged;
        for (const scene3d::SkinStatistics& sample : skin_samples) {
            for (const auto& [rname, rs] : sample.regions) {
                Sum& acc = merged[rname];
                acc.pore_mm += rs.pore_mm;
                acc.pore_spacing_mm += rs.pore_spacing_mm;
                acc.colour_spread += rs.colour_spread;
                acc.cr += static_cast<double>(rs.colour_mean.x);
                acc.cg += static_cast<double>(rs.colour_mean.y);
                acc.cb += static_cast<double>(rs.colour_mean.z);
                acc.gloss += rs.gloss;
                ++acc.n;
            }
        }
        scene3d::SkinStatistics avg;
        for (const auto& [rname, acc] : merged) {
            if (acc.n <= 0) {
                continue;
            }
            const double inv = 1.0 / static_cast<double>(acc.n);
            avg.regions.emplace_back(
                rname, scene3d::RegionSkin{.pore_mm = acc.pore_mm * inv,
                                           .pore_spacing_mm = acc.pore_spacing_mm * inv,
                                           .colour_spread = acc.colour_spread * inv,
                                           .gloss = acc.gloss * inv,
                                           .colour_mean = {static_cast<real_t>(acc.cr * inv),
                                                           static_cast<real_t>(acc.cg * inv),
                                                           static_cast<real_t>(acc.cb * inv)}});
        }
        if (!avg.regions.empty()) {
            learned.value().skin = std::move(avg);
        }
    }

    const std::string shapes_path = "faces/" + stem + std::string(world::kShapesSuffix);
    const std::string glb_path = "faces/" + stem + ".shapes.glb";
    const std::string glb_rel = stem + ".shapes.glb";
    auto serialized = scene3d::serialize_shape_space(base, learned.value(), glb_rel);
    if (!serialized) {
        return Reply::failure(serialized.error());
    }

    std::vector<std::pair<std::string, std::string>> writes;
    writes.emplace_back(shapes_path, std::move(serialized.value().first));
    writes.emplace_back(glb_path, std::move(serialized.value().second));

    json::Array written_files;
    written_files.reserve(writes.size());
    for (auto& [path, bytes] : writes) {
        json::Value entry = json::Object{};
        entry["path"] = path;
        entry["bytes"] = static_cast<std::int64_t>(bytes.size());
        entry["hash"] = sha256_hex(bytes).substr(0, 12);
        written_files.push_back(std::move(entry));
        auto before = session.read_project_file(path);
        if (!before) {
            return Reply::failure(before.error());
        }
        if (before.value() == bytes) {
            continue;
        }
        if (auto staged = session.stage_file(path, bytes); !staged) {
            return Reply::failure(staged.error());
        }
        session.add_undo_file(path, std::move(before).value(), std::move(bytes));
    }

    json::Array var_arr;
    var_arr.reserve(learned.value().variance.size());
    for (const double v : learned.value().variance) {
        var_arr.emplace_back(v);
    }

    json::Value result = json::Object{};
    result["shapes"] = shapes_path;
    result["files"] = std::move(written_files);
    result["modes"] = static_cast<std::int64_t>(learned.value().modes.size());
    result["variance"] = std::move(var_arr);
    return Reply::success(std::move(result));
}

Result<FacePortraitFrame>
render_face_portrait(Session& session, std::string_view face_path, std::string_view view,
                     std::array<std::uint32_t, 2> size, Vec4 background,
                     const std::vector<std::pair<std::string, float>>& expressions) {
    const std::string path(face_path);
    const bool face_file = world::is_face_path(path);
    if (!face_file && !world::is_character_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          quoted(path) + " is neither a .face.json nor a .character.json file");
    }
    const world::FileReader read = reader_of(session);
    auto text = read(path);
    if (!text) {
        return make_error(ErrorCode::NotFound, text.error().message);
    }
    std::string recipe_path = path;
    std::string recipe_text = text.value();
    auto input_doc = json::parse(text.value());
    if (!input_doc) {
        return make_error(ErrorCode::InvalidArgument, input_doc.error().message);
    }
    world::CharacterFace resolved_face;
    if (face_file) {
        if (const auto problems = world::validate_face(input_doc.value()); !problems.empty()) {
            return make_error(ErrorCode::InvalidArgument, quoted(path) + problems.front().path +
                                                              ": " + problems.front().message);
        }
        auto parsed = world::parse_face(input_doc.value(), read);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument, parsed.error().message);
        }
        resolved_face = std::move(parsed).value();
    } else {
        if (const auto problems = world::validate_character(input_doc.value()); !problems.empty()) {
            return make_error(ErrorCode::InvalidArgument, quoted(path) + problems.front().path +
                                                              ": " + problems.front().message);
        }
        auto parsed = world::parse_character(input_doc.value(), read);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument, parsed.error().message);
        }
        resolved_face = std::move(parsed.value().face);
    }
    const Vec2 viewport{static_cast<real_t>(size[0]), static_cast<real_t>(size[1])};
    if (resolved_face.head == "standard") {
        if (view == "cutout") {
            return make_error(ErrorCode::InvalidArgument,
                              "cutout view is not supported for standard heads yet");
        }
        auto ensured = ensure_face_base(session);
        if (!ensured) {
            return make_error(ErrorCode::PlatformFailure, ensured.error().message);
        }
        const std::shared_ptr<const scene3d::FaceBase> standard_base = std::move(ensured).value();
        const scene3d::ModelReader model_read = [&](std::string_view p) -> Result<std::string> {
            return read(p);
        };
        auto built_head = scene3d::build_standard_head(*standard_base, resolved_face, model_read);
        if (!built_head) {
            return make_error(ErrorCode::InvalidArgument, built_head.error().message);
        }
        const scene3d::Model model = std::move(built_head.value().model);
        const std::string model_path = ".slash/portrait/" + slug(path) + ".glb";
        auto glb = scene3d::write_glb(
            model, model_path, [](std::string_view /*p*/) -> Result<std::string> {
                return make_error(ErrorCode::NotFound, "no external file");
            });
        if (!glb) {
            return glb.error();
        }
        const scene3d::Bounds box = scene3d::bounds(model);
        const Vec3 center{(box.min.x + box.max.x) * static_cast<real_t>(0.5F),
                          (box.min.y + box.max.y) * static_cast<real_t>(0.5F),
                          (box.min.z + box.max.z) * static_cast<real_t>(0.5F)};
        const Vec3 half{(box.max.x - box.min.x) * static_cast<real_t>(0.5F),
                        (box.max.y - box.min.y) * static_cast<real_t>(0.5F),
                        (box.max.z - box.min.z) * static_cast<real_t>(0.5F)};
        float turn = 0.6F;
        if (view == "front") {
            turn = 0.0F;
        } else if (view == "side") {
            turn = kPi / 2.0F;
        }
        FacePortraitFrame frame;
        frame.head = "standard";
        frame.base_key = standard_base->key;
        const auto build = [&](Session& stage) -> Result<void> {
            auto staged = portrait::stage_model_3d(stage,
                                                   {.model = model_path,
                                                    .center = center,
                                                    .half_extents = half,
                                                    .turn = turn,
                                                    .expressions = expressions,
                                                    .background = background},
                                                   viewport);
            if (!staged) {
                return staged;
            }
            frame.has_camera = capture_stage_camera(stage, viewport, frame.view_projection);
            return {};
        };
        portrait::Files files;
        files[model_path] = std::move(glb).value();
        auto image = portrait::draw(session, files, build, viewport);
        if (!image) {
            return image.error();
        }
        frame.image = std::move(image).value();
        return frame;
    }

    if (face_file) {
        json::Value recipe;
        recipe["format"] = 1;
        recipe["name"] = "Portrait";
        recipe["face"]["from"] = path;
        recipe["hair"]["style"] = "none";
        recipe["clothing"] =
            json::Array{json::Object{{"kind", "shirt"}, {"color", json::Array{0.3, 0.32, 0.36}}}};
        recipe_text = json::write(recipe);
        recipe_path = ".slash/portrait/" + slug(path) + std::string(world::kCharacterSuffix);
    }
    auto doc = json::parse(recipe_text);
    if (!doc) {
        return make_error(ErrorCode::InvalidArgument, doc.error().message);
    }
    const world::FileReader staged_read = [&](std::string_view name) -> Result<std::string> {
        if (name == recipe_path) {
            return recipe_text;
        }
        return read(name);
    };
    auto recipe = world::parse_character(doc.value(), staged_read);
    if (!recipe) {
        return make_error(ErrorCode::InvalidArgument, recipe.error().message);
    }
    const world::HeadShape head = world::character_head(world::character_measures(recipe.value()));
    FacePortraitFrame frame;
    frame.head = resolved_face.head;
    const auto build = [&](Session& stage) -> Result<void> {
        if (view == "cutout") {
            const real_t ppm = (viewport.y * 0.7F) / (head.radii.y * 2.0F);
            return portrait::stage_2d(stage, recipe_path, static_cast<float>(ppm), false,
                                      expressions, background, viewport,
                                      {head.center.z, head.center.y});
        }
        float turn = 0.6F;
        if (view == "front") {
            turn = 0.0F;
        } else if (view == "side") {
            turn = kPi / 2.0F;
        }
        auto staged = portrait::stage_3d(stage,
                                         {.recipe = recipe_path,
                                          .turn = turn,
                                          .framing = portrait::Framing::Head,
                                          .expressions = expressions,
                                          .background = background},
                                         viewport);
        if (!staged) {
            return staged;
        }
        frame.has_camera = capture_stage_camera(stage, viewport, frame.view_projection);
        return {};
    };
    auto image = portrait::draw(session, recipe_path,
                                face_file ? std::optional<std::string>(recipe_text) : std::nullopt,
                                build, viewport);
    if (!image) {
        return image.error();
    }
    frame.image = std::move(image).value();
    return frame;
}

Result<std::shared_ptr<const scene3d::FaceBase>> ensure_face_base(Session& session) {
    const std::string& mode = session.options().face_data;
    const bool force_stand_in =
        mode == "stand_in" ||
        (mode.empty() && platform::environment_variable("SLASH_FACE_DATA") == "stand_in");
    auto res = scene3d::face_base(force_stand_in);
    if (res.ok() || force_stand_in) {
        return res;
    }
    if (res.error().code == ErrorCode::NotFound &&
        res.error().message.find("slash-cli data install face") != std::string::npos &&
        session.commands().find("data.install") != nullptr &&
        session.allowed(Capability::Network) && session.allowed(Capability::Build) &&
        !session.dry_running()) {
        json::Value install_params = json::Object{};
        install_params["packages"] = json::Array{"face"};
        const Reply installed = session.call("data.install", install_params);
        if (!installed.ok) {
            return make_error(ErrorCode::PlatformFailure, installed.message);
        }
        return scene3d::face_base(false);
    }
    return res;
}

void register_face_commands(Registry& registry) {
    using enum Capability;
    json::Value paths = property("array", "Faces to check, against every other. Default all.");
    paths["items"] = text_property("A .face.json or .character.json file.");
    registry.add({
        .name = "face.check",
        .description = "Checks the project's faces (.face.json files and characters' designed "
                       "faces, the presets others take theirs from aside) against the "
                       "storyboard's face_rules: sculpts far enough from every other face's "
                       "(and side profiles, for 2D), styles, sculpt control limits, marks and "
                       "palette. Returns errors with their file and JSON Pointer.",
        .capabilities = {Read, Filesystem},
        .effect = Effect::Read,
        .params = params_schema({{"paths", std::move(paths)},
                                 {"measures", property("boolean", "Also return how far apart each "
                                                                  "pair is. Default false.")}},
                                {}),
        .handler = face_check,
    });
    json::Value head_param = property("string", "Head kind: procedural (default) or standard.");
    head_param["enum"] = json::Array{"procedural", "standard"};
    json::Value style = property("string", "How it is sculpted. Default the brief's, else the "
                                           "face_rules' first, else realistic.");
    style["enum"] = json::Array{"realistic", "stylized", "toon", "painterly", "low_poly"};
    json::Value controls = property("object", "Sculpt controls to keep as given, each -1 to 1.");
    controls["additionalProperties"] =
        json::Object{{"type", "number"}, {"minimum", -1}, {"maximum", 1}};
    json::Value seed = property("integer", "Picks other candidates. Default 0.");
    seed["minimum"] = 0;
    json::Value candidates = property("integer", "How many to make and choose from. Default 12.");
    candidates["minimum"] = 1;
    candidates["maximum"] = 64;
    registry.add({
        .name = "face.generate",
        .description = "Writes a .face.json face from a brief (\"a stern old soldier with a scar "
                       "and a hooked nose\"): makes candidates leaning its sculpt controls, skin, "
                       "brows, beard and marks as the brief's words say, within the storyboard's "
                       "face_rules, and keeps the one least like the project's other faces. "
                       "Returns the file, the words it understood and ignored and its nearest "
                       "face.",
        .capabilities = {Read, Edit, Filesystem},
        .effect = Effect::Edit,
        .params = params_schema({{"name", text_property("Whose face.")},
                                 {"head", std::move(head_param)},
                                 {"brief", property("string", "What it looks like, in words.")},
                                 {"out", text_property("The file to write. Default "
                                                       "faces/<name>.face.json.")},
                                 {"style", std::move(style)},
                                 {"controls", std::move(controls)},
                                 {"seed", std::move(seed)},
                                 {"candidates", std::move(candidates)}},
                                {"name"}),
        .handler = face_generate,
    });
    json::Value view = property("string", "front, three_quarter (default) or side in 3D; cutout "
                                          "for the 2D cut-out's side-on head.");
    view["enum"] = json::Array{"front", "three_quarter", "side", "cutout"};
    json::Value size = property("array", "[width, height] in pixels. Default [256, 256].");
    size["items"] = json::Object{{"type", "integer"}, {"minimum", 16}, {"maximum", 2048}};
    size["minItems"] = 2;
    size["maxItems"] = 2;
    json::Value background = property("array", "[r, g, b], 0 to 1.");
    background["items"] = json::Object{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
    background["minItems"] = 3;
    background["maxItems"] = 3;
    json::Value expressions =
        property("object", "ARKit expression shapes by name, 0 to 1 (\"mouthSmileLeft\").");
    expressions["additionalProperties"] =
        json::Object{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
    registry.add({
        .name = "face.portrait",
        .description = "Draws a face's portrait into a PNG, as dialogue boxes and menus show "
                       "them: a .face.json file on a bald average head, or a character "
                       "recipe as it is, in 3D from the front, three quarters or the side, or "
                       "as its 2D cut-out, with expressions. Returns the file and its size.",
        .capabilities = {Read, Filesystem},
        .effect = Effect::Read,
        .params = params_schema({{"face", text_property("A .face.json or .character.json file.")},
                                 {"out", text_property("The PNG to write. Default "
                                                       "portraits/<file>.png.")},
                                 {"view", std::move(view)},
                                 {"size", std::move(size)},
                                 {"background", std::move(background)},
                                 {"expressions", std::move(expressions)}},
                                {"face"}),
        .handler = face_portrait,
    });
    json::Value inspect_sliders =
        property("array", "Region slider names to report in measures. Default: sliders the face "
                          "sets plus those past 3 sigma.");
    inspect_sliders["items"] = text_property("A region slider name or control alias.");
    registry.add({
        .name = "face.inspect",
        .description = "Inspects a .face.json or .character.json face: for a standard head, "
                       "returns real-unit measurements and +/-3 sigma ranges, drag residuals, "
                       "non-zero identity weights, out-of-range warnings, sculpt out_of_space_mm "
                       "and optional 76 standard landmarks in millimetres; for a procedural head, "
                       "returns its style and non-zero controls.",
        .capabilities = {Read, Filesystem},
        .effect = Effect::Read,
        .params = params_schema(
            {{"face", text_property("A .face.json or .character.json file.")},
             {"sliders", std::move(inspect_sliders)},
             {"landmarks", property("boolean", "Also return all 76 standard landmarks in "
                                               "millimetres. Default false.")}},
            {"face"}),
        .handler = face_inspect,
    });
    json::Value fit_maps = property(
        "object", "Optional scan texture paths (albedo, specular, normal, displacement) and "
                  "displacement_scale_mm (number or \"from_normal_map\").");
    json::Value disp_scale = property(
        "string", "Displacement map scale in millimetres per unit, or \"from_normal_map\".");
    disp_scale.as_object().erase("type");
    disp_scale["oneOf"] = json::Array{
        json::Object{{"type", "number"}, {"exclusiveMinimum", 0}},
        json::Object{{"type", "string"}, {"enum", json::Array{"from_normal_map"}}},
    };
    fit_maps["properties"] = json::Object{
        {"albedo", text_property("Scan albedo texture path.")},
        {"specular", text_property("Scan specular texture path.")},
        {"normal", text_property("Scan tangent-space normal map path.")},
        {"displacement", text_property("Scan displacement map path.")},
        {"displacement_scale_mm", std::move(disp_scale)},
    };
    fit_maps["additionalProperties"] = false;
    json::Value fit_lms = property("object", "Optional scan-space landmarks {<name>: [x, y, z]}.");
    fit_lms["additionalProperties"] = json::Object{
        {"type", "array"},
        {"items", json::Object{{"type", "number"}}},
        {"minItems", 3},
        {"maxItems", 3},
    };
    json::Value fit_rounds = property("object", "Optional solver round counts {shape, refine}.");
    fit_rounds["properties"] = json::Object{
        {"shape",
         json::Object{{"type", "integer"},
                      {"minimum", 1},
                      {"maximum", 64},
                      {"description", "Number of shape-space fitting rounds. Default 8."}}},
        {"refine",
         json::Object{{"type", "integer"},
                      {"minimum", 1},
                      {"maximum", 64},
                      {"description", "Number of Laplacian refinement rounds. Default 6."}}},
    };
    fit_rounds["additionalProperties"] = false;
    json::Value fit_size =
        property("integer", "Baked map size in pixels (power of two, 16 to 8192). Default 2048.");
    fit_size["minimum"] = 16;
    fit_size["maximum"] = 8192;
    registry.add({
        .name = "face.fit",
        .description =
            "Fits a 3D head scan onto the standard head base: cleans floating pieces, "
            "aligns by given landmarks or 24-orientation PCA + ICP, solves shape-space "
            "identity weights and Laplacian refinement, bakes albedo/normal/roughness/"
            "displacement maps onto the base UV layout, and writes faces/<slug>.face.json, "
            ".sculpt.glb and the four PNG maps with a fit-accuracy report.",
        .capabilities = {Read, Edit, Filesystem},
        .effect = Effect::Edit,
        .params = params_schema(
            {{"scan", text_property("Scan mesh path (.glb, .gltf, .obj or .fbx).")},
             {"name", text_property("Output face name (slugified into faces/<slug>.*).")},
             {"maps", std::move(fit_maps)},
             {"landmarks", std::move(fit_lms)},
             {"rounds", std::move(fit_rounds)},
             {"size", std::move(fit_size)},
             {"delight",
              property("boolean", "Delight scan albedo before transfer. Default true.")}},
            {"scan", "name"}),
        .handler = face_fit,
    });
    json::Value learn_faces =
        property("array", "Standard .face.json files to learn a shape space from (at least 3).");
    learn_faces["items"] = text_property("A standard .face.json file.");
    json::Value learn_keep =
        property("number", "Fraction of variance to keep, in (0, 1]. Default 0.995.");
    learn_keep["exclusiveMinimum"] = 0;
    learn_keep["maximum"] = 1;
    json::Value learn_max = property("integer", "Maximum principal modes to keep. Default 64.");
    learn_max["minimum"] = 1;
    learn_max["maximum"] = 256;
    registry.add({
        .name = "face.learn",
        .description = "Learns a principal-component shape space (.shapes.json + .shapes.glb) from "
                       "three or more standard .face.json faces on the active face base. Returns "
                       "the shapes path, written files, mode count and variance share per mode.",
        .capabilities = {Read, Edit, Filesystem},
        .effect = Effect::Edit,
        .params = params_schema(
            {{"faces", std::move(learn_faces)},
             {"name", text_property("Output space name (slugified into faces/<slug>.shapes.*).")},
             {"keep_variance", std::move(learn_keep)},
             {"max_modes", std::move(learn_max)},
             {"skin",
              property("boolean",
                       "Learn per-region skin statistics from fitted maps. Default true.")}},
            {"faces", "name"}),
        .handler = face_learn,
    });
}

}
