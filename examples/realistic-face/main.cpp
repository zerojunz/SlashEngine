#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/character.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_join.hpp"
#include "slash/scene3d/painted_face.hpp"
#include "slash/scene3d/skin_statistics.hpp"
#include "slash/scene3d/standard_head.hpp"
#include "slash/world/character.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/face.hpp"
#include "slash/world/painted_skin.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>

int main() {
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    slash::command::Registry commands;
    slash::command::register_builtin_commands(commands);
    slash::exporter::register_export_commands(commands);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::ostringstream tid;
    tid << std::this_thread::get_id();
    const std::string tag = std::to_string(stamp) + "-" + tid.str();
    const std::filesystem::path project_dir =
        std::filesystem::temp_directory_path() / ("slash-example-realistic-face-proj-" + tag);
    std::error_code ec;
    std::filesystem::create_directories(project_dir / "faces", ec);
    std::filesystem::create_directories(project_dir / "characters", ec);
    slash::scene3d::install_standard_head_source();

    slash::command::SessionOptions options;
    options.project_root = project_dir.string();
    options.capture_logs = false;
    options.face_data = "stand_in";
    slash::command::Session session(components, commands, options);

    const slash::command::Reply listed = session.call("data.list", slash::json::Object{});
    if (!listed.ok) {
        std::fprintf(stderr, "data.list failed: %s\n", listed.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::json::Value& value = listed.value;
    std::printf("stand_in: %s\n", value.find("stand_in")->as_bool() ? "true" : "false");
    for (const slash::json::Value& pkg : value.find("packages")->as_array()) {
        std::printf("package: %s %s (%s) installed=%s\n", pkg.find("name")->as_string().c_str(),
                    pkg.find("version")->as_string().c_str(),
                    pkg.find("license")->as_string().c_str(),
                    pkg.find("installed")->as_bool() ? "true" : "false");
    }

    const auto base = slash::scene3d::face_base(true);
    if (!base) {
        std::fprintf(stderr, "face_base failed: %s\n", base.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    slash::scene3d::set_face_base_source(
        [b = base.value()]() -> slash::Result<std::shared_ptr<const slash::scene3d::FaceBase>> {
            return b;
        });
    std::string surfaces;
    for (const slash::scene3d::ModelMaterial& mat : base.value()->rest.materials) {
        surfaces += (surfaces.empty() ? "" : ", ") + mat.name;
    }
    std::printf("base: %s (stand_in=%s)\n", base.value()->key.c_str(),
                base.value()->stand_in ? "true" : "false");
    std::printf("surfaces (%zu): %s\n", base.value()->rest.meshes[0].surfaces.size(),
                surfaces.c_str());
    std::printf("modes: %zu identity, %zu expressions\n", base.value()->identity.size(),
                base.value()->expressions.size());
    std::printf("landmarks: %zu\n", base.value()->landmarks.size());

    const std::filesystem::path cache =
        std::filesystem::temp_directory_path() / ("slash-example-realistic-face-cache-" + tag);
    if (const auto written = slash::scene3d::write_face_base(*base.value(), cache); !written) {
        std::fprintf(stderr, "write_face_base failed: %s\n", written.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto reloaded = slash::scene3d::read_face_base(cache);
    if (!reloaded) {
        std::fprintf(stderr, "read_face_base failed: %s\n", reloaded.error().message.c_str());
        std::filesystem::remove_all(cache, ec);
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto glb_size = std::filesystem::file_size(cache / "base.glb");
    const auto shapes_size = std::filesystem::file_size(cache / "base.shapes.json");
    std::printf("cached: vertices=%zu modes=%zu base.glb=%ju base.shapes.json=%ju\n",
                reloaded.value()->vertex_count(),
                reloaded.value()->identity.size() + reloaded.value()->expressions.size(),
                static_cast<std::uintmax_t>(glb_size), static_cast<std::uintmax_t>(shapes_size));
    std::filesystem::remove_all(cache, ec);

    const std::string hero_json =
        R"({"format":1,"head":"standard","identity":{"mode_00":0.5,"mode_01":-0.25},"regions":{"nose_bridge_height":2,"canthal_tilt_l":3,"canthal_tilt_r":3},"drags":[{"landmark":"nose_base_2","offset_mm":[0,0,2]}]})";
    const std::filesystem::path hero_path = project_dir / "faces" / "hero.face.json";
    if (const auto w = slash::platform::write_file(hero_path.string(), hero_json); !w) {
        std::fprintf(stderr, "write hero face failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }

    slash::json::Value inspect_params = slash::json::Object{};
    inspect_params["face"] = "faces/hero.face.json";
    const slash::command::Reply inspected = session.call("face.inspect", inspect_params);
    if (!inspected.ok) {
        std::fprintf(stderr, "face.inspect failed: %s\n", inspected.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    std::printf("inspect: %s\n",
                slash::json::write(inspected.value, slash::json::Style::Compact).c_str());

    const auto cp_idx = slash::world::face_slider_index("chin_projection");
    const double cp_sigma = (cp_idx && *cp_idx < base.value()->region_sliders.size() &&
                             base.value()->region_sliders[*cp_idx].sigma > 0.0)
                                ? base.value()->region_sliders[*cp_idx].sigma
                                : 1.0;
    const std::string extreme_json =
        std::string(R"({"format":1,"head":"standard","regions":{"chin_projection":)") +
        std::to_string(5.0 * cp_sigma) + "}}";
    if (const auto w = slash::platform::write_file(hero_path.string(), extreme_json); !w) {
        std::fprintf(stderr, "write extreme face failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply warned = session.call("face.inspect", inspect_params);
    if (!warned.ok) {
        std::fprintf(stderr, "face.inspect extreme failed: %s\n", warned.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    for (const slash::json::Value& w : warned.value.find("warnings")->as_array()) {
        std::printf("warning: %s %s\n", w.find("pointer")->as_string().c_str(),
                    w.find("message")->as_string().c_str());
    }

    const std::string hero_char =
        R"({"format":1,"name":"Hero","face":{"head":"standard","regions":{"mouth_width":4}}})";
    const std::filesystem::path char_path = project_dir / "characters" / "hero.character.json";
    if (const auto w = slash::platform::write_file(char_path.string(), hero_char); !w) {
        std::fprintf(stderr, "write hero character failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply placed =
        session.call("character.place",
                     slash::json::parse(
                         R"({"recipe":"characters/hero.character.json","id":"hero","at":[0,0,0]})")
                         .value());
    if (!placed.ok) {
        std::fprintf(stderr, "character.place failed: %s\n", placed.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply checked = session.call("character.check", slash::json::Object{});
    if (!checked.ok) {
        std::fprintf(stderr, "character.check failed: %s\n", checked.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto parsed_char =
        slash::world::parse_character(slash::json::parse(hero_char).value(), {});
    const auto built_head =
        slash::scene3d::build_standard_head(*base.value(), parsed_char.value().face, {});
    const slash::world::StandardHeadInfo info =
        slash::scene3d::standard_head_info(built_head.value());
    std::printf("character: placed=hero check_errors=%zu head=%.3fx%.3fx%.3f neck=%.3f\n",
                checked.value.find("errors")->as_array().size(), static_cast<double>(info.width),
                static_cast<double>(info.height), static_cast<double>(info.depth),
                static_cast<double>(info.neck_radius));
    std::printf("bust_bones: Neck, Head, Jaw, LeftEye, RightEye\n");

    slash::scene3d::StandInScanOptions scan_opts;
    scan_opts.weights = {1.0F, -0.5F, 0.4F};
    scan_opts.rotation_radians = {static_cast<slash::real_t>(0.1),
                                  static_cast<slash::real_t>(-0.05),
                                  static_cast<slash::real_t>(0.02)};
    scan_opts.translation_mm = {static_cast<slash::real_t>(2.0), static_cast<slash::real_t>(-1.0),
                                static_cast<slash::real_t>(3.0)};
    scan_opts.scale = 1.02F;
    scan_opts.noise_mm = 0.02F;
    scan_opts.keep_triangles = 0.9F;
    scan_opts.seed = 3;
    const slash::scene3d::StandInScan scan = slash::scene3d::stand_in_scan(scan_opts);
    const auto scan_glb = slash::scene3d::write_glb(
        scan.scan, "scans/sample.glb", [](std::string_view /*p*/) -> slash::Result<std::string> {
            return slash::make_error(slash::ErrorCode::NotFound, "none");
        });
    if (!scan_glb) {
        std::fprintf(stderr, "write sample scan failed: %s\n", scan_glb.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    std::filesystem::create_directories(project_dir / "scans", ec);
    if (const auto w = slash::platform::write_file((project_dir / "scans" / "sample.glb").string(),
                                                   scan_glb.value());
        !w) {
        std::fprintf(stderr, "save sample scan failed: %s\n", w.error().message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto& lm_names = slash::world::standard_landmark_names();
    slash::json::Value fit_lms = slash::json::Object{};
    for (const std::size_t idx : {std::size_t{8}, std::size_t{30}, std::size_t{36}, std::size_t{45},
                                  std::size_t{48}, std::size_t{54}}) {
        const slash::Vec3 p = scan.landmark_points[idx];
        fit_lms[std::string(lm_names[idx])] = slash::json::Array{
            static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
    }
    slash::json::Value fit_params = slash::json::Object{};
    fit_params["scan"] = "scans/sample.glb";
    fit_params["name"] = "Scanned";
    fit_params["size"] = 128;
    fit_params["delight"] = false;
    fit_params["landmarks"] = std::move(fit_lms);
    const slash::command::Reply fit_reply = session.call("face.fit", fit_params);
    if (!fit_reply.ok) {
        std::fprintf(stderr, "face.fit failed: %s\n", fit_reply.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::json::Value& rep = *fit_reply.value.find("report");
    std::printf("fit: files=%zu mean_mm=%.3f p95_mm=%.3f within_1mm=%.3f unfitted=%lld\n",
                fit_reply.value.find("files")->as_array().size(), rep.find("mean_mm")->as_double(),
                rep.find("p95_mm")->as_double(), rep.find("within_1mm")->as_double(),
                static_cast<long long>(rep.find("unfitted")->as_int()));
    const slash::command::Reply fit_inspect = session.call(
        "face.inspect", slash::json::parse(R"({"face":"faces/scanned.face.json"})").value());
    if (!fit_inspect.ok) {
        std::fprintf(stderr, "face.inspect fitted failed: %s\n", fit_inspect.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::json::Value& fit_id = *fit_inspect.value.find("identity");
    std::printf("fit_inspect: mode_00=%.3f mode_01=%.3f mode_02=%.3f\n",
                fit_id.find("mode_00") != nullptr ? fit_id.find("mode_00")->as_double() : 0.0,
                fit_id.find("mode_01") != nullptr ? fit_id.find("mode_01")->as_double() : 0.0,
                fit_id.find("mode_02") != nullptr ? fit_id.find("mode_02")->as_double() : 0.0);

    slash::json::Array learned_inputs;
    const std::array<std::array<float, 3>, 4> cast_weights = {{
        {1.0F, -0.4F, 0.3F},
        {-0.8F, 0.9F, -0.2F},
        {0.5F, 0.6F, -0.9F},
        {-0.3F, -0.7F, 0.8F},
    }};
    for (std::size_t idx = 0; idx < cast_weights.size(); ++idx) {
        slash::scene3d::StandInScanOptions s_opts;
        s_opts.weights = {cast_weights[idx][0], cast_weights[idx][1], cast_weights[idx][2]};
        s_opts.noise_mm = 0.02F;
        s_opts.keep_triangles = 0.9F;
        s_opts.seed = static_cast<std::uint32_t>(idx + 1U);
        const slash::scene3d::StandInScan sc = slash::scene3d::stand_in_scan(s_opts);
        const std::string sc_rel = "scans/seed_" + std::to_string(idx + 1U) + ".glb";
        const auto sc_glb = slash::scene3d::write_glb(
            sc.scan, sc_rel, [](std::string_view /*p*/) -> slash::Result<std::string> {
                return slash::make_error(slash::ErrorCode::NotFound, "none");
            });
        if (!sc_glb ||
            !slash::platform::write_file((project_dir / sc_rel).string(), sc_glb.value()).ok()) {
            std::fprintf(stderr, "write seed scan failed\n");
            std::filesystem::remove_all(project_dir, ec);
            return 1;
        }
        slash::json::Value lms_obj = slash::json::Object{};
        for (const std::size_t li : {std::size_t{8}, std::size_t{30}, std::size_t{36},
                                     std::size_t{45}, std::size_t{48}, std::size_t{54}}) {
            const slash::Vec3 p = sc.landmark_points[li];
            lms_obj[std::string(lm_names[li])] = slash::json::Array{
                static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
        }
        slash::json::Value fp = slash::json::Object{};
        fp["scan"] = sc_rel;
        fp["name"] = "Seed" + std::to_string(idx + 1U);
        fp["size"] = 64;
        fp["delight"] = false;
        fp["landmarks"] = std::move(lms_obj);
        const slash::command::Reply fr = session.call("face.fit", fp);
        if (!fr.ok) {
            std::fprintf(stderr, "face.fit seed failed: %s\n", fr.message.c_str());
            std::filesystem::remove_all(project_dir, ec);
            return 1;
        }
        learned_inputs.emplace_back(fr.value.find("face")->as_string());
    }
    slash::json::Value learn_params = slash::json::Object{};
    learn_params["faces"] = std::move(learned_inputs);
    learn_params["name"] = "Studio";
    const slash::command::Reply learn_reply = session.call("face.learn", learn_params);
    if (!learn_reply.ok) {
        std::fprintf(stderr, "face.learn failed: %s\n", learn_reply.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const auto& var_arr = learn_reply.value.find("variance")->as_array();
    std::printf("learn: modes=%lld variance=",
                static_cast<long long>(learn_reply.value.find("modes")->as_int()));
    for (std::size_t i = 0; i < var_arr.size(); ++i) {
        std::printf("%s%.3f", i == 0 ? "" : ",", var_arr[i].as_double());
    }
    std::printf("\n");
    const std::string learned_face =
        R"({"format":1,"head":"standard","shape_space":"faces/studio.shapes.json","identity":{"mode_00":1.0}})";
    if (!slash::platform::write_file((project_dir / "faces" / "studio_hero.face.json").string(),
                                     learned_face)
             .ok()) {
        std::fprintf(stderr, "write studio_hero face failed\n");
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    const slash::command::Reply studio_inspect = session.call(
        "face.inspect", slash::json::parse(R"({"face":"faces/studio_hero.face.json"})").value());
    if (!studio_inspect.ok) {
        std::fprintf(stderr, "face.inspect studio_hero failed: %s\n",
                     studio_inspect.message.c_str());
        std::filesystem::remove_all(project_dir, ec);
        return 1;
    }
    std::printf("learned_face: mode_00=%.3f\n",
                studio_inspect.value.find("identity")->find("mode_00")->as_double());

    {
        const auto parsed_hero =
            slash::world::parse_face(slash::json::parse(hero_json).value(), {});
        const auto hero_head =
            slash::scene3d::build_standard_head(*base.value(), parsed_hero.value(), {});
        if (!hero_head) {
            std::fprintf(stderr, "build hero head failed: %s\n", hero_head.error().message.c_str());
            std::filesystem::remove_all(project_dir, ec);
            return 1;
        }
        const auto sw = slash::render::create_software_device();
        constexpr std::uint32_t kCapSize = 64;
        auto color_target =
            sw->create_texture({.width = kCapSize, .height = kCapSize, .render_target = true});
        auto region_target =
            sw->create_texture({.width = kCapSize, .height = kCapSize, .render_target = true});
        const auto& skin_surf = hero_head.value().model.meshes[0].surfaces[0];
        auto skin_mesh = sw->create_mesh(skin_surf.vertices, skin_surf.indices);
        const auto& skin_model_mat = hero_head.value().model.materials[0];
        slash::render::TextureId rough_tex = slash::render::TextureId::None;
        if (skin_model_mat.roughness_image >= 0) {
            const auto& rimg =
                hero_head.value()
                    .model.images[static_cast<std::size_t>(skin_model_mat.roughness_image)]
                    .image;
            auto created_tex =
                sw->create_texture({.width = rimg.width, .height = rimg.height}, rimg.pixels);
            if (created_tex) {
                rough_tex = created_tex.value();
            }
        }
        slash::render::Material3D skin_mat;
        skin_mat.look = slash::render::SurfaceLook::Skin;
        skin_mat.albedo = {0.78F, 0.56F, 0.46F, 1.0F};
        skin_mat.roughness = skin_model_mat.standard.roughness;
        skin_mat.roughness_texture = {.texture = rough_tex};
        skin_mat.roughness_channel = slash::render::TextureChannel::Green;
        skin_mat.skin.roughness_2 = skin_model_mat.standard.skin_roughness_2;
        skin_mat.skin.lobe_mix = skin_model_mat.standard.skin_lobe_mix;
        skin_mat.skin.scatter_distance_mm = skin_model_mat.standard.scatter_distance_mm;
        skin_mat.subsurface = 1.0F;
        skin_mat.transmittance = true;

        float min_y = 1e9F;
        float max_y = -1e9F;
        for (const auto& v : skin_surf.vertices) {
            min_y = std::min(min_y, v.position[1]);
            max_y = std::max(max_y, v.position[1]);
        }
        const float mid_y = 0.5F * (min_y + max_y);
        slash::render::Scene3D cap_scene;
        cap_scene.method = slash::render::RenderMethod::ForwardPlus;
        cap_scene.subsurface.quality = slash::render::SubsurfaceQuality::High;
        cap_scene.camera =
            slash::render::look_at({0.0F, mid_y, 0.42F}, {0.0F, mid_y, 0.0F}, {0.0F, 1.0F, 0.0F});
        cap_scene.projection = slash::render::perspective(35.0F, 1.0F, 0.02F, 5.0F);
        cap_scene.ambient = {0.06F, 0.06F, 0.07F};
        cap_scene.ambient_energy = 1.0F;
        cap_scene.lights = {
            {.type = slash::render::LightType::Directional,
             .color = {1.0F, 0.96F, 0.92F},
             .energy = 2.0F,
             .direction = {0.6124F, -0.5F, -0.6124F}},
            {.type = slash::render::LightType::Directional,
             .color = {0.92F, 0.95F, 1.0F},
             .energy = 1.0F,
             .direction = {-0.8660F, -0.1F, -0.4899F}},
            {.type = slash::render::LightType::Directional,
             .color = {1.0F, 0.98F, 0.95F},
             .energy = 1.2F,
             .direction = {0.5F, -0.35F, 0.7921F}},
        };
        constexpr std::array<float, 16> kId{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        static_cast<void>(
            sw->begin_frame({.target = color_target.value(), .clear = {}, .scene = cap_scene}));
        static_cast<void>(sw->draw_mesh(skin_mesh.value(), kId, skin_mat));
        static_cast<void>(sw->end_frame());
        const slash::render::Image cap_img = sw->read_texture(color_target.value()).value();

        struct RegInfo {
            const char* name;
            slash::scene3d::FaceRegion reg;
            std::array<std::uint8_t, 3> rgb;
        };
        constexpr std::array<RegInfo, 7> kRegs{{
            {"forehead", slash::scene3d::FaceRegion::Forehead, {255, 0, 0}},
            {"eyes", slash::scene3d::FaceRegion::Eyes, {0, 255, 0}},
            {"nose", slash::scene3d::FaceRegion::Nose, {0, 0, 255}},
            {"cheeks", slash::scene3d::FaceRegion::Cheeks, {255, 255, 0}},
            {"mouth", slash::scene3d::FaceRegion::Mouth, {255, 0, 255}},
            {"chin", slash::scene3d::FaceRegion::Chin, {0, 255, 255}},
            {"ears", slash::scene3d::FaceRegion::Ears, {255, 128, 0}},
        }};
        std::vector<slash::render::Vertex3D> reg_verts;
        reg_verts.reserve(skin_surf.indices.size());
        for (std::size_t t = 0; t + 2U < skin_surf.indices.size(); t += 3U) {
            const std::size_t i0 = skin_surf.indices[t];
            const std::size_t i1 = skin_surf.indices[t + 1U];
            const std::size_t i2 = skin_surf.indices[t + 2U];
            const auto reg = i0 < base.value()->regions.size() ? base.value()->regions[i0]
                                                               : slash::scene3d::FaceRegion::Scalp;
            std::array<std::uint8_t, 4> col{0, 0, 0, 255};
            for (const RegInfo& ri : kRegs) {
                if (ri.reg == reg) {
                    col = {ri.rgb[0], ri.rgb[1], ri.rgb[2], 255};
                    break;
                }
            }
            for (const std::size_t idx : {i0, i1, i2}) {
                slash::render::Vertex3D v = skin_surf.vertices[idx];
                v.rgba = col;
                reg_verts.push_back(v);
            }
        }
        auto reg_mesh = sw->create_mesh(reg_verts, {});
        slash::render::Material3D reg_mat;
        reg_mat.unshaded = true;
        reg_mat.vertex_color_use_as_albedo = true;
        slash::render::Scene3D reg_scene = cap_scene;
        reg_scene.lights.clear();
        reg_scene.post.tonemapper = slash::render::Tonemapper::Linear;
        static_cast<void>(
            sw->begin_frame({.target = region_target.value(), .clear = {}, .scene = reg_scene}));
        static_cast<void>(sw->draw_mesh(reg_mesh.value(), kId, reg_mat));
        static_cast<void>(sw->end_frame());
        const slash::render::Image reg_img = sw->read_texture(region_target.value()).value();

        std::printf("skin_capture:");
        for (const RegInfo& ri : kRegs) {
            double lum_sum = 0.0;
            std::size_t count = 0;
            for (std::size_t p = 0; p < std::size_t{kCapSize} * kCapSize; ++p) {
                const std::size_t off = p * 4U;
                if (reg_img.pixels[off + 0U] == ri.rgb[0] &&
                    reg_img.pixels[off + 1U] == ri.rgb[1] &&
                    reg_img.pixels[off + 2U] == ri.rgb[2]) {
                    const double r = static_cast<double>(cap_img.pixels[off + 0U]) / 255.0;
                    const double g = static_cast<double>(cap_img.pixels[off + 1U]) / 255.0;
                    const double b = static_cast<double>(cap_img.pixels[off + 2U]) / 255.0;
                    lum_sum += (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
                    ++count;
                }
            }
            const double mean = count > 0U ? (lum_sum / static_cast<double>(count)) : 0.0;
            std::printf(" %s=%.4f", ri.name, mean);
        }
        std::printf("\n");

        if (rough_tex != slash::render::TextureId::None) {
            sw->destroy_texture(rough_tex);
        }
        sw->destroy_mesh(reg_mesh.value());
        sw->destroy_mesh(skin_mesh.value());
        sw->destroy_texture(region_target.value());
        sw->destroy_texture(color_target.value());

        const slash::world::SkinCanvas hero_canvas =
            slash::scene3d::skin_canvas(*base.value(), hero_head.value(), 512);
        const auto img_hash = [](const slash::render::Image& img) -> std::string {
            const std::string_view bytes(reinterpret_cast<const char*>(img.pixels.data()),
                                         img.pixels.size());
            return slash::sha256_hex(bytes).substr(0, 12);
        };
        for (const float melanin : {0.1F, 0.5F, 0.9F}) {
            for (const float age : {25.0F, 70.0F}) {
                slash::world::CharacterFace pf = parsed_hero.value();
                pf.tone.melanin = melanin;
                pf.age = age;
                pf.skin.resolution = 512;
                const slash::world::PaintedSkin ps = slash::world::paint_skin(hero_canvas, pf);
                const slash::scene3d::SkinStatistics st = slash::scene3d::measure_skin(
                    *base.value(), hero_head.value(), ps.albedo, ps.cavity, ps.roughness);
                double nose_pore = 0.0;
                for (const auto& [rname, rskin] : st.regions) {
                    if (rname == "nose") {
                        nose_pore = rskin.pore_mm;
                        break;
                    }
                }
                std::printf("painted_skin melanin=%.1f age=%.0f: albedo=%s normal=%s roughness=%s "
                            "cavity=%s scatter=%s nose_pore_mm=%.3f\n",
                            static_cast<double>(melanin), static_cast<double>(age),
                            img_hash(ps.albedo).c_str(), img_hash(ps.normal).c_str(),
                            img_hash(ps.roughness).c_str(), img_hash(ps.cavity).c_str(),
                            img_hash(ps.scatter).c_str(), nose_pore);
            }
        }

        if (hero_head.value().model.meshes[0].surfaces.size() > 1U) {
            const auto& eye_surf = hero_head.value().model.meshes[0].surfaces[1];
            const auto& eye_m = hero_head.value().model.materials[static_cast<std::size_t>(
                eye_surf.material >= 0 ? eye_surf.material : 1)];
            std::array<float, 3> eye_center{0.0F, 0.0F, 0.0F};
            for (const auto& v : eye_surf.vertices) {
                eye_center[0] += v.position[0];
                eye_center[1] += v.position[1];
                eye_center[2] += v.position[2];
            }
            const float inv =
                1.0F / static_cast<float>(std::max<std::size_t>(eye_surf.vertices.size(), 1U));
            eye_center[0] *= inv;
            eye_center[1] *= inv;
            eye_center[2] *= inv;

            auto eye_target =
                sw->create_texture({.width = 64, .height = 64, .render_target = true});
            auto eye_mesh = sw->create_mesh(eye_surf.vertices, eye_surf.indices);
            slash::render::TextureId eye_tex = slash::render::TextureId::None;
            if (eye_m.albedo_image >= 0 && static_cast<std::size_t>(eye_m.albedo_image) <
                                               hero_head.value().model.images.size()) {
                const auto& ei = hero_head.value()
                                     .model.images[static_cast<std::size_t>(eye_m.albedo_image)]
                                     .image;
                if (auto made = sw->create_texture(
                        {.width = ei.width, .height = ei.height, .srgb = true}, ei.pixels);
                    made) {
                    eye_tex = made.value();
                }
            }
            const auto capture_eye = [&](float angle_deg, float dilate) {
                slash::render::Material3D em;
                em.look = slash::render::SurfaceLook::Eye;
                em.albedo = {1.0F, 1.0F, 1.0F, 1.0F};
                em.albedo_texture = {.texture = eye_tex, .repeat = false};
                em.roughness = 0.02F;
                em.eye.ior = eye_m.standard.eye_ior;
                em.eye.iris_radius_mm = eye_m.standard.eye_iris_radius_mm;
                em.eye.iris_depth_mm = eye_m.standard.eye_iris_depth_mm;
                em.eye.pupil = eye_m.standard.eye_pupil;
                em.eye.limbus_mm = eye_m.standard.eye_limbus_mm;
                em.eye.radius_mm = eye_m.standard.eye_radius_mm;
                slash::scene3d::apply_eye_shape_weights("eye_left", {{"pupilDilateLeft", dilate}},
                                                        em);
                const float rad = angle_deg * (std::numbers::pi_v<float> / 180.0F);
                const slash::Vec2f cs = slash::cos_sin(rad);
                const float d = 0.042F;
                slash::render::Scene3D es;
                es.method = slash::render::RenderMethod::ForwardPlus;
                es.camera = slash::render::look_at(
                    {eye_center[0] + (d * cs.y), eye_center[1], eye_center[2] + (d * cs.x)},
                    {eye_center[0], eye_center[1], eye_center[2] + 0.008F}, {0.0F, 1.0F, 0.0F});
                es.projection = slash::render::perspective(34.0F, 1.0F, 0.002F, 2.0F);
                es.ambient = {0.25F, 0.25F, 0.25F};
                es.ambient_energy = 1.0F;
                es.lights = {{.type = slash::render::LightType::Directional,
                              .color = {1.0F, 0.98F, 0.95F},
                              .energy = 2.2F,
                              .direction = {-0.3F, -0.4F, -0.85F}}};
                static_cast<void>(sw->begin_frame({.target = eye_target.value(),
                                                   .clear = {0.4F, 0.4F, 0.4F, 1.0F},
                                                   .scene = es}));
                static_cast<void>(sw->draw_mesh(eye_mesh.value(), kId, em));
                static_cast<void>(sw->end_frame());
                const slash::render::Image img = sw->read_texture(eye_target.value()).value();
                double cx = 0.0;
                double cy = 0.0;
                std::size_t pupil_px = 0;
                for (std::uint32_t y = 12; y + 12 < img.height; ++y) {
                    for (std::uint32_t x = 12; x + 12 < img.width; ++x) {
                        const std::size_t o = ((std::size_t{y} * img.width) + x) * 4U;
                        const int r = img.pixels[o];
                        const int g = img.pixels[o + 1U];
                        const int b = img.pixels[o + 2U];
                        const int lum = (r + g + b) / 3;
                        if (lum < 66 && std::abs(r - b) < 12) {
                            cx += static_cast<double>(x);
                            cy += static_cast<double>(y);
                            ++pupil_px;
                        }
                    }
                }
                if (pupil_px > 0U) {
                    cx /= static_cast<double>(pupil_px);
                    cy /= static_cast<double>(pupil_px);
                }
                return std::tuple{cx, cy, pupil_px};
            };
            const auto [cx0, cy0, px0] = capture_eye(0.0F, 0.0F);
            const auto eye30 = capture_eye(30.0F, 0.0F);
            const auto eye1 = capture_eye(0.0F, 1.0F);
            std::printf("eye_capture: straight_center=(%.1f,%.1f) off30_center=(%.1f,%.1f) "
                        "pupil_px_0=%zu pupil_px_1=%zu\n",
                        cx0, cy0, std::get<0>(eye30), std::get<1>(eye30), px0, std::get<2>(eye1));
            if (eye_tex != slash::render::TextureId::None) {
                sw->destroy_texture(eye_tex);
            }
            sw->destroy_mesh(eye_mesh.value());
            sw->destroy_texture(eye_target.value());
        }
    }

    std::filesystem::remove_all(project_dir, ec);
    return 0;
}
