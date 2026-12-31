#include "fbx.hpp"

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/math.hpp"
#include "slash/core/sha256.hpp"
#include "slash/exporter/commands.hpp"
#include "slash/exporter/data.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/face_join.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) {
        path = fs::temp_directory_path() / ("slash-face-data-test-" + name);
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

slash::exporter::DataPackage make_test_package(const fs::path& root, const std::string& name,
                                               const std::string& license_text) {
    const fs::path src = root / ("src-" + name);
    std::error_code ec;
    fs::create_directories(src, ec);
    REQUIRE(slash::platform::write_file((src / "LICENSE").string(), license_text).ok());
    REQUIRE(slash::platform::write_file((src / "mesh.txt").string(), "v 0 0 0\n").ok());
    const fs::path archive = root / (name + ".tar.gz");
    slash::platform::ProcessOptions opts;
    auto tar = slash::platform::run_process(
        {"tar", "-czf", archive.string(), "-C", src.string(), "LICENSE", "mesh.txt"}, opts);
    REQUIRE(tar.ok());
    REQUIRE(tar.value().exit_code == 0);
    auto archive_sha = slash::exporter::sha256_file(archive);
    REQUIRE(archive_sha.ok());
    slash::exporter::DataPackage pkg;
    pkg.download.name = name;
    pkg.download.version = "v1";
    pkg.download.description = "test data package";
    pkg.download.url = "file://" + fs::absolute(archive).string();
    pkg.download.sha256 = archive_sha.value();
    pkg.download.folder = name;
    pkg.license = "MIT";
    pkg.license_file = "LICENSE";
    pkg.license_sha256 = slash::sha256_hex(license_text);
    pkg.notice = "Test notice";
    pkg.size = static_cast<std::uint64_t>(fs::file_size(archive));
    return pkg;
}

}

TEST_CASE("face data: the manifest lists the two packages with allowed licences") {
    const auto& packages = slash::exporter::data_packages();
    REQUIRE(packages.size() == 2);
    CHECK(packages[0].download.name == "ict-facekit-light");
    CHECK(packages[0].license == "MIT");
    CHECK(packages[0].download.sha256.size() == 64);
    CHECK(packages[0].license_sha256.size() == 64);
    CHECK(packages[1].download.name == "momentum-human-rig");
    CHECK(packages[1].license == "Apache-2.0");
    CHECK(packages[1].download.sha256.size() == 64);
    CHECK(packages[1].license_sha256.size() == 64);
}

TEST_CASE("face data: install unpacks, checks both hashes and marks the folder") {
    TempDir tmp("install-ok");
    const fs::path install_root = tmp.path / "data";
    const auto pkg = make_test_package(tmp.path, "demo", "MIT License\n");
    CHECK_FALSE(slash::exporter::installed_data(pkg, install_root).has_value());

    auto first = slash::exporter::install_data(pkg, install_root);
    REQUIRE(first.ok());
    CHECK(first.value() == fs::absolute(install_root / "demo"));
    auto found = slash::exporter::installed_data(pkg, install_root);
    REQUIRE(found.has_value());
    CHECK(fs::is_regular_file(*found / "mesh.txt"));

    auto second = slash::exporter::install_data(pkg, install_root);
    REQUIRE(second.ok());
    CHECK(second.value() == *found);

    auto broken_force = pkg;
    broken_force.download.sha256[0] = broken_force.download.sha256[0] == 'a' ? 'b' : 'a';
    auto failed_force = slash::exporter::install_data(broken_force, install_root, {}, true);
    CHECK_FALSE(failed_force.ok());
    auto preserved = slash::exporter::installed_data(pkg, install_root);
    REQUIRE(preserved.has_value());
    CHECK(fs::is_regular_file(*preserved / "mesh.txt"));

    auto ok_force = slash::exporter::install_data(pkg, install_root, {}, true);
    REQUIRE(ok_force.ok());
    CHECK(slash::exporter::installed_data(pkg, install_root).has_value());
}

TEST_CASE("face data: a wrong archive hash or licence hash installs nothing") {
    TempDir tmp("bad-hash");
    const fs::path install_root = tmp.path / "data";
    auto bad_archive = make_test_package(tmp.path, "bad-arch", "MIT License\n");
    bad_archive.download.sha256[0] = bad_archive.download.sha256[0] == 'a' ? 'b' : 'a';
    auto r1 = slash::exporter::install_data(bad_archive, install_root);
    CHECK_FALSE(r1.ok());
    CHECK(r1.error().message.find("SHA-256") != std::string::npos);
    CHECK_FALSE(fs::exists(install_root / "bad-arch"));
    CHECK_FALSE(fs::exists(install_root / ".partial-bad-arch"));

    auto bad_lic = make_test_package(tmp.path, "bad-lic", "MIT License\n");
    bad_lic.license_sha256[0] = bad_lic.license_sha256[0] == 'a' ? 'b' : 'a';
    auto r2 = slash::exporter::install_data(bad_lic, install_root);
    CHECK_FALSE(r2.ok());
    CHECK(r2.error().message.find("LICENSE") != std::string::npos);
    CHECK_FALSE(fs::exists(install_root / "bad-lic"));
    CHECK_FALSE(fs::exists(install_root / ".partial-bad-lic"));
}

TEST_CASE("face data: a cut-off download is never used") {
    TempDir tmp("cutoff");
    const fs::path install_root = tmp.path / "data";
    const auto pkg = make_test_package(tmp.path, "half", "MIT License\n");
    fs::create_directories(install_root / "half");
    REQUIRE(
        slash::platform::write_file((install_root / "half" / "mesh.txt").string(), "partial").ok());
    CHECK_FALSE(slash::exporter::installed_data(pkg, install_root).has_value());

    auto installed = slash::exporter::install_data(pkg, install_root);
    REQUIRE(installed.ok());
    CHECK(slash::exporter::installed_data(pkg, install_root).has_value());
}

TEST_CASE("face data: data.install refuses an unknown package with a closest match") {
    slash::world::ComponentRegistry components;
    slash::command::Registry registry;
    slash::exporter::register_export_commands(registry);
    slash::command::SessionOptions opts;
    opts.write_files = false;
    opts.capabilities = {slash::command::Capability::Read, slash::command::Capability::Network,
                         slash::command::Capability::Build};
    slash::command::Session session(components, registry, opts);

    const slash::command::Reply list_reply = session.call("data.list", slash::json::Object{});
    REQUIRE(list_reply.ok);
    REQUIRE(list_reply.value.find("packages") != nullptr);
    CHECK(list_reply.value.find("packages")->as_array().size() == 2);

    slash::json::Value bad_params;
    bad_params["packages"] = slash::json::Array{"ict-facekit"};
    const slash::command::Reply reply = session.call("data.install", bad_params);
    CHECK_FALSE(reply.ok);
    REQUIRE(reply.data.find("path") != nullptr);
    CHECK(reply.data.find("path")->as_string() == "/packages/0");
    CHECK(reply.message.find("ict-facekit-light") != std::string::npos);
}

TEST_CASE("face data: base cache builds, rebuilds on missing base.glb, rejects stale version, and "
          "auto-installs on face.portrait") {
    TempDir tmp("base-cache");
    const fs::path src = tmp.path / "src";
    const fs::path ict_src = src / "ict-facekit-light";
    const fs::path mhr_src = src / "momentum-human-rig";
    std::error_code ec;
    fs::create_directories(ict_src / "FaceXModel", ec);
    fs::create_directories(mhr_src / "assets", ec);

    const std::string mit_text = "MIT License\n";
    const std::string apache_text = "Apache License 2.0\n";
    REQUIRE(slash::platform::write_file((ict_src / "LICENSE").string(), mit_text).ok());
    REQUIRE(slash::platform::write_file((mhr_src / "assets" / "LICENSE.txt").string(), apache_text)
                .ok());

    constexpr int kGrid = 12;
    constexpr double kRadius = 0.11;
    std::ostringstream obj;
    obj.precision(8);
    for (int y = 0; y < kGrid; ++y) {
        const double v = static_cast<double>(y) / static_cast<double>(kGrid - 1);
        const double py = (v - 0.5) * 0.11;
        for (int x = 0; x < kGrid; ++x) {
            const double u = static_cast<double>(x) / static_cast<double>(kGrid - 1);
            const double px = (u - 0.5) * 0.11;
            const double pz =
                std::sqrt(std::max(1e-6, (kRadius * kRadius) - (px * px) - (py * py)));
            obj << "v " << px << ' ' << py << ' ' << pz << '\n';
        }
    }
    for (int y = 0; y < kGrid; ++y) {
        for (int x = 0; x < kGrid; ++x) {
            obj << "vt " << (static_cast<double>(x) / (kGrid - 1)) << ' '
                << (static_cast<double>(y) / (kGrid - 1)) << '\n';
        }
    }
    for (int y = 0; y < kGrid - 1; ++y) {
        for (int x = 0; x < kGrid - 1; ++x) {
            const int a = (y * kGrid) + x + 1;
            const int b = a + 1;
            const int c = a + kGrid;
            const int d = c + 1;
            obj << "f " << a << '/' << a << ' ' << b << '/' << b << ' ' << d << '/' << d << '\n';
            obj << "f " << a << '/' << a << ' ' << d << '/' << d << ' ' << c << '/' << c << '\n';
        }
    }
    REQUIRE(slash::platform::write_file(
                (ict_src / "FaceXModel" / "generic_neutral_mesh.obj").string(), obj.str())
                .ok());

    std::vector<std::array<double, 3>> sp_verts;
    std::vector<std::array<std::uint32_t, 3>> sp_tris;
    {
        const double t = (1.0 + std::sqrt(5.0)) * 0.5;
        const auto add_norm = [&](double x, double y, double z) {
            const double l = std::sqrt((x * x) + (y * y) + (z * z));
            sp_verts.push_back({(x / l) * kRadius, (y / l) * kRadius, (z / l) * kRadius});
        };
        add_norm(-1, t, 0);
        add_norm(1, t, 0);
        add_norm(-1, -t, 0);
        add_norm(1, -t, 0);
        add_norm(0, -1, t);
        add_norm(0, 1, t);
        add_norm(0, -1, -t);
        add_norm(0, 1, -t);
        add_norm(t, 0, -1);
        add_norm(t, 0, 1);
        add_norm(-t, 0, -1);
        add_norm(-t, 0, 1);
        sp_tris = {{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11},
                   {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                   {3, 9, 4},  {3, 4, 2},  {3, 2, 6},   {3, 6, 8},  {3, 8, 9},
                   {4, 9, 5},  {2, 4, 11}, {6, 2, 10},  {8, 6, 7},  {9, 8, 1}};
        for (int sub = 0; sub < 2; ++sub) {
            std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> cache;
            const auto mid = [&](std::uint32_t a, std::uint32_t b) -> std::uint32_t {
                const auto key = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
                const auto it = cache.find(key);
                if (it != cache.end()) {
                    return it->second;
                }
                const auto idx = static_cast<std::uint32_t>(sp_verts.size());
                add_norm(sp_verts[a][0] + sp_verts[b][0], sp_verts[a][1] + sp_verts[b][1],
                         sp_verts[a][2] + sp_verts[b][2]);
                cache.emplace(key, idx);
                return idx;
            };
            std::vector<std::array<std::uint32_t, 3>> next;
            for (const auto& f : sp_tris) {
                const std::uint32_t ab = mid(f[0], f[1]);
                const std::uint32_t bc = mid(f[1], f[2]);
                const std::uint32_t ca = mid(f[2], f[0]);
                next.push_back({f[0], ab, ca});
                next.push_back({f[1], bc, ab});
                next.push_back({f[2], ca, bc});
                next.push_back({ab, bc, ca});
            }
            sp_tris = std::move(next);
        }
    }
    slash::test::Fbx fbx;
    fbx.unit_scale = 100.0;
    std::vector<double> pos;
    for (const auto& v : sp_verts) {
        pos.insert(pos.end(), {v[0], v[1], v[2]});
    }
    std::vector<std::int32_t> polys;
    for (const auto& f : sp_tris) {
        polys.insert(polys.end(), {static_cast<std::int32_t>(f[0]), static_cast<std::int32_t>(f[1]),
                                   -static_cast<std::int32_t>(f[2]) - 1});
    }
    fbx.geometry(100, "Skull", std::move(pos), std::move(polys));
    fbx.model(200, "SkullModel");
    fbx.connect(100, 200);
    fbx.connect(200, 0);
    REQUIRE(
        slash::platform::write_file((mhr_src / "assets" / "lod1.fbx").string(), fbx.binary()).ok());

    const auto pack_dir = [&](const fs::path& folder, const std::string& name,
                              const std::string& lic, const std::string& lic_rel,
                              const std::string& lic_text) {
        const fs::path archive = tmp.path / (name + ".tar.gz");
        slash::platform::ProcessOptions po;
        auto r = slash::platform::run_process(
            {"tar", "-czf", archive.string(), "-C", folder.string(), "."}, po);
        REQUIRE(r.ok());
        REQUIRE(r.value().exit_code == 0);
        auto sha = slash::exporter::sha256_file(archive);
        REQUIRE(sha.ok());
        slash::exporter::DataPackage pkg;
        pkg.download.name = name;
        pkg.download.version = "v1";
        pkg.download.description = "synthetic";
        pkg.download.url = "file://" + fs::absolute(archive).string();
        pkg.download.sha256 = sha.value();
        pkg.download.folder = name;
        pkg.license = lic;
        pkg.license_file = lic_rel;
        pkg.license_sha256 = slash::sha256_hex(lic_text);
        pkg.notice = "Synthetic notice";
        pkg.size = static_cast<std::uint64_t>(fs::file_size(archive));
        return pkg;
    };

    const std::vector<slash::exporter::DataPackage> test_pkgs = {
        pack_dir(ict_src, "ict-facekit-light", "MIT", "LICENSE", mit_text),
        pack_dir(mhr_src, "momentum-human-rig", "Apache-2.0", "assets/LICENSE.txt", apache_text),
    };

    const fs::path data_root = tmp.path / "data";
    struct Guard {
        ~Guard() {
            slash::exporter::set_data_packages_for_test({});
            slash::exporter::set_data_dir_for_test({});
            slash::scene3d::set_face_base_source({});
        }
    } guard;
    slash::exporter::set_data_packages_for_test(test_pkgs);
    slash::exporter::set_data_dir_for_test(data_root);
    slash::scene3d::set_face_base_source(slash::exporter::installed_face_base_source(data_root));

    const fs::path project = tmp.path / "project";
    fs::create_directories(project / "faces", ec);
    REQUIRE(slash::platform::write_file((project / "faces" / "hero.face.json").string(),
                                        R"({"format":1,"head":"standard"})")
                .ok());

    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    slash::command::Registry registry;
    slash::command::register_builtin_commands(registry);
    slash::exporter::register_export_commands(registry);

    {
        slash::command::SessionOptions opts;
        opts.project_root = project.string();
        opts.face_data = "installed";
        opts.capabilities = {slash::command::Capability::Read, slash::command::Capability::Edit,
                             slash::command::Capability::Filesystem};
        slash::command::Session no_net(components, registry, opts);
        slash::json::Value p = slash::json::Object{};
        p["face"] = "faces/hero.face.json";
        const auto fail_real = no_net.call("face.portrait", p);
        CHECK_FALSE(fail_real.ok);
        CHECK(fail_real.message.find("slash-cli data install face") != std::string::npos);
        CHECK_FALSE(fs::exists(data_root / "heads"));
        CHECK_FALSE(fs::exists(project / "portraits"));

        slash::command::SessionOptions dry_opts = opts;
        dry_opts.write_files = false;
        slash::command::Session no_net_dry(components, registry, dry_opts);
        const auto fail_dry = no_net_dry.call("face.portrait", p);
        CHECK_FALSE(fail_dry.ok);
        CHECK(fail_dry.message.find("slash-cli data install face") != std::string::npos);
        CHECK_FALSE(fs::exists(data_root / "heads"));
        CHECK_FALSE(fs::exists(project / "portraits"));
    }

    {
        slash::command::SessionOptions opts;
        opts.project_root = project.string();
        opts.face_data = "installed";
        opts.capabilities = {slash::command::Capability::Read, slash::command::Capability::Edit,
                             slash::command::Capability::Filesystem,
                             slash::command::Capability::Network,
                             slash::command::Capability::Build};
        slash::command::Session with_net(components, registry, opts);
        slash::json::Value p = slash::json::Object{};
        p["face"] = "faces/hero.face.json";
        const auto ok_portrait = with_net.call("face.portrait", p);
        REQUIRE_MESSAGE(ok_portrait.ok, ok_portrait.message);
        REQUIRE(ok_portrait.value.find("head") != nullptr);
        CHECK(ok_portrait.value.find("head")->as_string() == "standard");
        REQUIRE(ok_portrait.value.find("base_key") != nullptr);
        CHECK(ok_portrait.value.find("base_key")->as_string() == slash::exporter::face_base_key());
        REQUIRE(ok_portrait.value.find("out") != nullptr);
        const fs::path png_path = project / ok_portrait.value.find("out")->as_string();
        REQUIRE(fs::is_regular_file(png_path));
        const auto png_bytes = slash::platform::read_file(png_path.string());
        REQUIRE(png_bytes.ok());
        const auto decoded = slash::render::decode_image(png_bytes.value());
        REQUIRE(decoded.ok());
        CHECK(decoded.value().width == 256);
        CHECK(decoded.value().height == 256);
        int fg_pixels = 0;
        const auto& px = decoded.value().pixels;
        const std::uint8_t bg_r = px[0];
        const std::uint8_t bg_g = px[1];
        const std::uint8_t bg_b = px[2];
        for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
            if (std::abs(static_cast<int>(px[i + 0]) - static_cast<int>(bg_r)) > 12 ||
                std::abs(static_cast<int>(px[i + 1]) - static_cast<int>(bg_g)) > 12 ||
                std::abs(static_cast<int>(px[i + 2]) - static_cast<int>(bg_b)) > 12) {
                ++fg_pixels;
            }
        }
        CHECK(fg_pixels > 5000);

        slash::json::Value p2 = slash::json::Object{};
        p2["face"] = "faces/hero.face.json";
        p2["out"] = "portraits/hero-reloaded.png";
        const auto reloaded_portrait = with_net.call("face.portrait", p2);
        REQUIRE_MESSAGE(reloaded_portrait.ok, reloaded_portrait.message);
        const auto png2_bytes =
            slash::platform::read_file((project / "portraits/hero-reloaded.png").string());
        REQUIRE(png2_bytes.ok());
        const auto decoded2 = slash::render::decode_image(png2_bytes.value());
        REQUIRE(decoded2.ok());
        CHECK(decoded2.value().pixels == decoded.value().pixels);
    }

    const std::string key = slash::exporter::face_base_key();
    const fs::path cache_dir = data_root / "heads" / key;
    REQUIRE(fs::is_regular_file(cache_dir / "base.glb"));
    REQUIRE(fs::is_regular_file(cache_dir / "base.shapes.json"));
    REQUIRE(fs::is_regular_file(cache_dir / "regions.json"));

    const auto glb_before = slash::platform::read_file((cache_dir / "base.glb").string());
    REQUIRE(glb_before.ok());
    const std::string hash_before = slash::sha256_hex(glb_before.value());

    fs::remove(cache_dir / "base.glb", ec);
    REQUIRE_FALSE(fs::exists(cache_dir / "base.glb"));
    const auto rebuilt = slash::scene3d::face_base(false);
    REQUIRE(rebuilt.ok());
    const auto glb_after = slash::platform::read_file((cache_dir / "base.glb").string());
    REQUIRE(glb_after.ok());
    CHECK(slash::sha256_hex(glb_after.value()) == hash_before);

    const fs::path stale_dir = data_root / "heads" / "stale00000000000";
    fs::create_directories(stale_dir, ec);
    REQUIRE(
        slash::platform::write_file(
            (stale_dir / "base.shapes.json").string(),
            R"({"code":0,"key":"stale","stand_in":false,"modes":[],"landmarks":[],"regions":[]})")
            .ok());
    REQUIRE(slash::platform::write_file((stale_dir / "base.glb").string(), glb_after.value()).ok());
    REQUIRE(slash::platform::write_file((stale_dir / "regions.json").string(), "[]").ok());
    CHECK_FALSE(slash::scene3d::read_face_base(stale_dir).ok());

    {
        slash::scene3d::FaceBase flattened = *rebuilt.value();
        for (auto& node : flattened.rest.nodes) {
            node.parent = -1;
        }
        const fs::path flat_dir = data_root / "heads" / "flat000000000000";
        REQUIRE(slash::scene3d::write_face_base(flattened, flat_dir).ok());
        CHECK_FALSE(slash::scene3d::read_face_base(flat_dir).ok());
    }

    {
        const fs::path bad_sigma_dir = data_root / "heads" / "sigma00000000000";
        fs::create_directories(bad_sigma_dir, ec);
        REQUIRE(
            slash::platform::write_file((bad_sigma_dir / "base.glb").string(), glb_after.value())
                .ok());
        REQUIRE(slash::platform::write_file((bad_sigma_dir / "regions.json").string(), "[]").ok());
        const auto valid_shapes =
            slash::platform::read_file((cache_dir / "base.shapes.json").string());
        REQUIRE(valid_shapes.ok());
        auto parsed_shapes = slash::json::parse(valid_shapes.value());
        REQUIRE(parsed_shapes.ok());
        auto* modes_ptr = parsed_shapes.value().find("modes");
        REQUIRE(modes_ptr != nullptr);
        REQUIRE(modes_ptr->is_array());
        REQUIRE(!modes_ptr->as_array().empty());
        modes_ptr->as_array()[0]["sigma"] = 1e-100;
        REQUIRE(slash::platform::write_file(
                    (bad_sigma_dir / "base.shapes.json").string(),
                    slash::json::write(parsed_shapes.value(), slash::json::Style::Compact))
                    .ok());
        CHECK_FALSE(slash::scene3d::read_face_base(bad_sigma_dir).ok());

        modes_ptr->as_array()[0]["sigma"] = 1e100;
        REQUIRE(slash::platform::write_file(
                    (bad_sigma_dir / "base.shapes.json").string(),
                    slash::json::write(parsed_shapes.value(), slash::json::Style::Compact))
                    .ok());
        CHECK_FALSE(slash::scene3d::read_face_base(bad_sigma_dir).ok());
    }

    const fs::path broken_root = tmp.path / "broken-data";
    const fs::path bad_ict = src / "bad-ict";
    fs::create_directories(bad_ict / "FaceXModel", ec);
    REQUIRE(slash::platform::write_file((bad_ict / "LICENSE").string(), mit_text).ok());
    REQUIRE(slash::platform::write_file(
                (bad_ict / "FaceXModel" / "generic_neutral_mesh.obj").string(), "# empty\n")
                .ok());
    const std::vector<slash::exporter::DataPackage> broken_pkgs = {
        pack_dir(bad_ict, "ict-facekit-light", "MIT", "LICENSE", mit_text),
        pack_dir(mhr_src, "momentum-human-rig", "Apache-2.0", "assets/LICENSE.txt", apache_text),
    };
    slash::exporter::set_data_packages_for_test(broken_pkgs);
    slash::exporter::set_data_dir_for_test(broken_root);
    slash::scene3d::set_face_base_source(slash::exporter::installed_face_base_source(broken_root));
    {
        slash::command::SessionOptions opts;
        opts.face_data = "installed";
        opts.capabilities = {slash::command::Capability::Read, slash::command::Capability::Network,
                             slash::command::Capability::Build};
        slash::command::Session broken_session(components, registry, opts);
        slash::json::Value params = slash::json::Object{};
        params["packages"] = slash::json::Array{"face"};
        const auto bad_install = broken_session.call("data.install", params);
        CHECK_FALSE(bad_install.ok);
    }
}
