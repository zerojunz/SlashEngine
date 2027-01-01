#include "commands_internal.hpp"

#include "slash/ai/config.hpp"
#include "slash/ai/provider.hpp"
#include "slash/ai/transport.hpp"
#include "slash/command/face.hpp"
#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_fit.hpp"
#include "slash/scene3d/model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ai::detail {
namespace {

using command::Capability;
using command::Reply;
using command::Session;
using json::property;

constexpr std::string_view kLandmarkInstructions =
    "You review a front portrait of a 3D face with green landmark markers drawn on it. "
    "Report whether the landmark placement looks right (verdict \"good\") or needs adjustment "
    "(verdict \"fix\") with concise per-landmark findings.";

constexpr std::string_view kLikenessInstructions =
    "You review a fitted 3D face portrait (left) next to its reference scan (right). "
    "Report whether the likeness is accurate (verdict \"good\") or needs adjustment "
    "(verdict \"fix\") with concise findings.";

constexpr std::string_view kLikenessPortraitOnlyInstructions =
    "You review a front portrait of a 3D face. "
    "Report whether the facial proportions and likeness look right (verdict \"good\") or need "
    "adjustment (verdict \"fix\") with concise findings.";

json::Value review_output_schema() {
    json::Value finding = json::Object{};
    finding["type"] = "object";
    finding["required"] = json::Array{"note"};
    finding["additionalProperties"] = false;
    finding["properties"] = json::Object{
        {"landmark", property("string", "Optional standard landmark name.")},
        {"note", property("string", "Short actionable note.")},
    };
    json::Value schema = json::Object{};
    schema["type"] = "object";
    schema["required"] = json::Array{"verdict", "findings"};
    schema["additionalProperties"] = false;
    schema["properties"] = json::Object{
        {"verdict", json::Object{{"type", "string"}, {"enum", json::Array{"good", "fix"}}}},
        {"findings", json::Object{{"type", "array"}, {"items", std::move(finding)}}},
    };
    return schema;
}

void draw_marker(render::Image& img, int cx, int cy) {
    const int w = static_cast<int>(img.width);
    const int h = static_cast<int>(img.height);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int x = cx + dx;
            const int y = cy + dy;
            if (x < 0 || x >= w || y < 0 || y >= h) {
                continue;
            }
            const auto off = ((static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                              static_cast<std::size_t>(x)) *
                             4U;
            img.pixels[off + 0U] = 40U;
            img.pixels[off + 1U] = 240U;
            img.pixels[off + 2U] = 80U;
            img.pixels[off + 3U] = 255U;
        }
    }
}

bool overlay_landmarks_projected(render::Image& img, const json::Value& lms,
                                 const std::array<float, 16>& vp) {
    if (!lms.is_object() || img.width == 0 || img.height == 0) {
        return false;
    }
    const auto w = static_cast<double>(img.width);
    const auto h = static_cast<double>(img.height);
    std::size_t drawn = 0;
    for (const auto& [name, val] : lms.as_object()) {
        (void)name;
        if (!val.is_array() || val.as_array().size() < 3U) {
            continue;
        }
        const double x = val.as_array()[0].as_double() * 0.001;
        const double y = val.as_array()[1].as_double() * 0.001;
        const double z = val.as_array()[2].as_double() * 0.001;
        const double cx = (static_cast<double>(vp[0]) * x) + (static_cast<double>(vp[4]) * y) +
                          (static_cast<double>(vp[8]) * z) + static_cast<double>(vp[12]);
        const double cy = (static_cast<double>(vp[1]) * x) + (static_cast<double>(vp[5]) * y) +
                          (static_cast<double>(vp[9]) * z) + static_cast<double>(vp[13]);
        const double cw = (static_cast<double>(vp[3]) * x) + (static_cast<double>(vp[7]) * y) +
                          (static_cast<double>(vp[11]) * z) + static_cast<double>(vp[15]);
        if (!(cw > 1e-6)) {
            continue;
        }
        const double inv_w = 1.0 / cw;
        const double sx = ((cx * inv_w) + 1.0) * 0.5 * w;
        const double sy = (1.0 - (cy * inv_w)) * 0.5 * h;
        const auto px = static_cast<int>(std::floor(sx));
        const auto py = static_cast<int>(std::floor(sy));
        draw_marker(img, px, py);
        ++drawn;
    }
    return drawn > 0U;
}

render::Image render_scan_front(const scene3d::ScanMesh& scan, std::uint32_t width,
                                std::uint32_t height) {
    render::Image img;
    img.width = width;
    img.height = height;
    img.srgb = true;
    img.pixels.assign(static_cast<std::size_t>(width) * height * 4U, 0U);
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
        img.pixels[(i * 4U) + 0U] = 36U;
        img.pixels[(i * 4U) + 1U] = 38U;
        img.pixels[(i * 4U) + 2U] = 44U;
        img.pixels[(i * 4U) + 3U] = 255U;
    }
    if (scan.positions.empty() || scan.indices.size() < 3U) {
        return img;
    }
    double min_x = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const Vec3& p : scan.positions) {
        min_x = std::min(min_x, static_cast<double>(p.x));
        max_x = std::max(max_x, static_cast<double>(p.x));
        min_y = std::min(min_y, static_cast<double>(p.y));
        max_y = std::max(max_y, static_cast<double>(p.y));
    }
    const double span = std::max({1e-6, max_x - min_x, max_y - min_y}) * 1.25;
    const double cx = 0.5 * (min_x + max_x);
    const double cy = 0.5 * (min_y + max_y);
    const auto w = static_cast<double>(width);
    const auto h = static_cast<double>(height);
    std::vector<double> zbuf(static_cast<std::size_t>(width) * height,
                             -std::numeric_limits<double>::infinity());

    const auto project = [&](Vec3 p) -> std::array<double, 3> {
        const double sx = (0.5 + ((static_cast<double>(p.x) - cx) / span)) * (w - 1.0);
        const double sy = (0.5 - ((static_cast<double>(p.y) - cy) / span)) * (h - 1.0);
        return {sx, sy, static_cast<double>(p.z)};
    };
    const auto edge = [](double ax, double ay, double bx, double by, double px, double py) {
        return ((px - ax) * (by - ay)) - ((py - ay) * (bx - ax));
    };

    for (std::size_t t = 0; t + 2U < scan.indices.size(); t += 3U) {
        const std::uint32_t i0 = scan.indices[t + 0U];
        const std::uint32_t i1 = scan.indices[t + 1U];
        const std::uint32_t i2 = scan.indices[t + 2U];
        if (i0 >= scan.positions.size() || i1 >= scan.positions.size() ||
            i2 >= scan.positions.size()) {
            continue;
        }
        const auto s0 = project(scan.positions[i0]);
        const auto s1 = project(scan.positions[i1]);
        const auto s2 = project(scan.positions[i2]);
        const double area = edge(s0[0], s0[1], s1[0], s1[1], s2[0], s2[1]);
        if (std::abs(area) < 1e-6) {
            continue;
        }
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({s0[0], s1[0], s2[0]}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({s0[1], s1[1], s2[1]}))));
        const int x1 = std::min(static_cast<int>(width) - 1,
                                static_cast<int>(std::ceil(std::max({s0[0], s1[0], s2[0]}))));
        const int y1 = std::min(static_cast<int>(height) - 1,
                                static_cast<int>(std::ceil(std::max({s0[1], s1[1], s2[1]}))));
        const double inv_area = 1.0 / area;
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const double px = static_cast<double>(x) + 0.5;
                const double py = static_cast<double>(y) + 0.5;
                const double w0 = edge(s1[0], s1[1], s2[0], s2[1], px, py) * inv_area;
                const double w1 = edge(s2[0], s2[1], s0[0], s0[1], px, py) * inv_area;
                const double w2 = 1.0 - w0 - w1;
                if (w0 < 0.0 || w1 < 0.0 || w2 < 0.0) {
                    continue;
                }
                const double z = (w0 * s0[2]) + (w1 * s1[2]) + (w2 * s2[2]);
                const auto at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) +
                                static_cast<std::size_t>(x);
                if (z <= zbuf[at]) {
                    continue;
                }
                zbuf[at] = z;
                double nz = 0.7;
                if (i0 < scan.normals.size() && i1 < scan.normals.size() &&
                    i2 < scan.normals.size()) {
                    const double nx = (w0 * static_cast<double>(scan.normals[i0].x)) +
                                      (w1 * static_cast<double>(scan.normals[i1].x)) +
                                      (w2 * static_cast<double>(scan.normals[i2].x));
                    const double ny = (w0 * static_cast<double>(scan.normals[i0].y)) +
                                      (w1 * static_cast<double>(scan.normals[i1].y)) +
                                      (w2 * static_cast<double>(scan.normals[i2].y));
                    const double nzv = (w0 * static_cast<double>(scan.normals[i0].z)) +
                                       (w1 * static_cast<double>(scan.normals[i1].z)) +
                                       (w2 * static_cast<double>(scan.normals[i2].z));
                    const double nl = std::sqrt((nx * nx) + (ny * ny) + (nzv * nzv));
                    if (nl > 1e-6) {
                        nz = std::max(0.15,
                                      (0.3 * (nx / nl)) + (0.3 * (ny / nl)) + (0.85 * (nzv / nl)));
                    }
                }
                const double shade = std::clamp(0.25 + (0.75 * nz), 0.0, 1.0);
                img.pixels[(at * 4U) + 0U] = static_cast<std::uint8_t>(std::llround(205.0 * shade));
                img.pixels[(at * 4U) + 1U] = static_cast<std::uint8_t>(std::llround(168.0 * shade));
                img.pixels[(at * 4U) + 2U] = static_cast<std::uint8_t>(std::llround(148.0 * shade));
                img.pixels[(at * 4U) + 3U] = 255U;
            }
        }
    }
    return img;
}

render::Image composite_side_by_side(const render::Image& left, const render::Image& right) {
    render::Image out;
    out.width = left.width + right.width;
    out.height = std::max(left.height, right.height);
    out.srgb = true;
    out.pixels.assign(static_cast<std::size_t>(out.width) * out.height * 4U, 255U);
    for (std::uint32_t y = 0; y < left.height; ++y) {
        for (std::uint32_t x = 0; x < left.width; ++x) {
            const std::size_t src = ((static_cast<std::size_t>(y) * left.width) + x) * 4U;
            const std::size_t dst = ((static_cast<std::size_t>(y) * out.width) + x) * 4U;
            for (std::size_t c = 0; c < 4U; ++c) {
                out.pixels[dst + c] = left.pixels[src + c];
            }
        }
    }
    for (std::uint32_t y = 0; y < right.height; ++y) {
        for (std::uint32_t x = 0; x < right.width; ++x) {
            const std::size_t src = ((static_cast<std::size_t>(y) * right.width) + x) * 4U;
            const std::size_t dst =
                ((static_cast<std::size_t>(y) * out.width) + left.width + x) * 4U;
            for (std::size_t c = 0; c < 4U; ++c) {
                out.pixels[dst + c] = right.pixels[src + c];
            }
        }
    }
    return out;
}

Reply face_review(Session& session, const json::Value& params) {
    const std::string& face_path = params.find("face")->as_string();
    const std::string& what = params.find("what")->as_string();
    const json::Value* scan_val = params.find("scan");
    const std::string scan_path =
        scan_val != nullptr && scan_val->is_string() ? scan_val->as_string() : std::string();

    auto portrait = command::render_face_portrait(session, face_path, "front", {256, 256});
    if (!portrait) {
        return failure_at(portrait.error(), "/face");
    }
    render::Image review_image = std::move(portrait.value().image);
    if (auto ensured = render::ensure_pixels(review_image); !ensured) {
        return Reply::failure(ensured.error());
    }

    if (what == "landmarks") {
        json::Value inspect_params = json::Object{};
        inspect_params["face"] = face_path;
        inspect_params["landmarks"] = true;
        Reply inspected = session.call("face.inspect", inspect_params);
        if (!inspected.ok) {
            return inspected;
        }
        const json::Value* lms = inspected.value.find("landmarks");
        if (lms == nullptr || !lms->is_object() || lms->as_object().empty()) {
            return failure_at(command::code::kInvalidParams, "/face",
                              "face has no standard landmarks to review");
        }
        if (!portrait.value().has_camera) {
            return Reply::failure(
                make_error(ErrorCode::PlatformFailure, "portrait camera projection unavailable"));
        }
        if (!overlay_landmarks_projected(review_image, *lms, portrait.value().view_projection)) {
            return Reply::failure(
                make_error(ErrorCode::InvalidArgument, "no landmarks projected onto the portrait"));
        }
    } else if (what == "likeness" && !scan_path.empty()) {
        auto scan_bytes = session.read_project_file(scan_path);
        if (!scan_bytes) {
            return Reply::failure(scan_bytes.error());
        }
        const std::optional<std::string>& maybe_scan = scan_bytes.value();
        if (!maybe_scan.has_value()) {
            return failure_at(command::code::kNotFound, "/scan",
                              "\"" + scan_path + "\" does not exist");
        }
        const scene3d::ModelReader reader = [&session](std::string_view p) -> Result<std::string> {
            auto f = session.read_project_file(p);
            if (!f) {
                return f.error();
            }
            if (!f.value()) {
                return make_error(ErrorCode::NotFound, "missing file");
            }
            return std::move(*f.value());
        };
        auto scan_model = scene3d::load_model(*maybe_scan, scan_path, reader);
        if (!scan_model) {
            return failure_at(scan_model.error(), "/scan");
        }
        auto scan_mesh = scene3d::prepare_scan(scan_model.value(), reader);
        if (!scan_mesh) {
            return failure_at(scan_mesh.error(), "/scan");
        }
        const render::Image scan_img =
            render_scan_front(scan_mesh.value(), review_image.width, review_image.height);
        review_image = composite_side_by_side(review_image, scan_img);
    }

    auto encoded = render::encode_png(review_image);
    if (!encoded) {
        return Reply::failure(encoded.error());
    }
    std::string image_bytes = std::move(encoded).value();

    auto config = load_config(session.options().project_root);
    if (!config) {
        return Reply::failure(config.error());
    }
    std::string role;
    if (const json::Value* r = params.find("role"); r != nullptr && r->is_string()) {
        role = r->as_string();
    } else if (config.value().roles.contains("review")) {
        role = "review";
    }

    OpenOptions open_opts;
    open_opts.project_root = session.options().project_root;
    open_opts.write_replays = session.options().write_files && session.allowed(Capability::Network);
    if (!session.allowed(Capability::Network)) {
        open_opts.transport =
            refusing_transport("this session may not call models: it lacks the network capability");
    }
    auto opened = open(config.value(), role, open_opts);
    if (!opened) {
        return params.find("role") != nullptr ? failure_at(opened.error(), "/role")
                                              : Reply::failure(opened.error());
    }

    std::string_view instructions = kLandmarkInstructions;
    if (what == "likeness") {
        instructions =
            scan_path.empty() ? kLikenessPortraitOnlyInstructions : kLikenessInstructions;
    }
    Request request;
    request.messages.push_back({.role = Role::System, .text = std::string(instructions)});
    Message user{.role = Role::User};
    user.text = "Review face \"" + face_path + "\" for " + what +
                (scan_path.empty() ? "." : (" against scan \"" + scan_path + "\"."));
    user.images.push_back({"image/png", std::move(image_bytes)});
    request.messages.push_back(std::move(user));
    request.output_schema = review_output_schema();

    auto response = opened.value().provider->complete(request);
    if (!response) {
        if (!session.allowed(Capability::Network) &&
            response.error().code == ErrorCode::PermissionDenied) {
            json::Value data;
            data["capability"] = "network";
            return Reply::failure(command::code::kPermissionDenied, response.error().message,
                                  std::move(data));
        }
        return Reply::failure(response.error());
    }
    const json::Value& output = response.value().output;
    if (const auto errors = json::validate(output, request.output_schema); !errors.empty()) {
        return Reply::failure(make_error(ErrorCode::InvalidArgument,
                                         "the model's reply does not match the review schema: " +
                                             errors.front().message));
    }

    json::Value out = json::Object{};
    out["verdict"] = *output.find("verdict");
    out["findings"] = *output.find("findings");
    out["advisory"] = true;
    if (response.value().replayed) {
        out["replayed"] = true;
    }
    return Reply::success(std::move(out));
}

}

void register_face_review(command::Registry& registry) {
    json::Value what = property("string", R"(What to check: "landmarks" or "likeness".)");
    what["enum"] = json::Array{"landmarks", "likeness"};
    json::Value schema = json::Object{};
    schema["type"] = "object";
    schema["required"] = json::Array{"face", "what"};
    schema["additionalProperties"] = false;
    schema["properties"] = json::Object{
        {"face", property("string", "A .face.json or .character.json file to review.")},
        {"scan", property("string", "Optional scan mesh path for side-by-side likeness review.")},
        {"what", std::move(what)},
        {"role", property("string", "A role or provider from providers.json. Default: \"review\" "
                                    "when configured, else the default role.")},
    };
    registry.add({
        .name = "face.review",
        .description = "Renders a face portrait (with landmark markers for \"landmarks\" or side "
                       "by side with a scan for \"likeness\") and asks the providers.json review "
                       "model for an advisory verdict (\"good\" or \"fix\") and findings. Writes "
                       "nothing; without the network capability answers only from the replay file.",
        .capabilities = {Capability::Read, Capability::Filesystem, Capability::Network},
        .effect = command::Effect::Read,
        .params = std::move(schema),
        .handler = face_review,
        .checks_network_capability = true,
    });
}

}
