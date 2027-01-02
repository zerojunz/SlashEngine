#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/exporter/data.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_join.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

Result<std::string> fs_reader(std::string_view path) {
    return platform::read_file(std::string(path));
}

}

std::string face_base_key(const std::vector<DataPackage>& packages) {
    std::vector<std::pair<std::string, std::string>> pairs;
    pairs.reserve(packages.size());
    for (const DataPackage& pkg : packages) {
        pairs.emplace_back(pkg.download.name, pkg.download.sha256);
    }
    std::ranges::sort(pairs);

    json::Array pkg_arr;
    for (const auto& [name, hash] : pairs) {
        pkg_arr.emplace_back(json::Array{name, hash});
    }
    json::Value canonical = json::Object{};
    canonical["code"] = static_cast<std::int64_t>(scene3d::kStandardHeadVersion);
    canonical["lod"] = static_cast<std::int64_t>(1);
    canonical["packages"] = std::move(pkg_arr);
    const std::string hex = sha256_hex(json::write(canonical, json::Style::Compact));
    return hex.substr(0, 16);
}

std::string face_base_key() {
    return face_base_key(data_packages());
}

scene3d::FaceBaseSource installed_face_base_source(const fs::path& dir_override) {
    return [dir_override]() -> Result<std::shared_ptr<const scene3d::FaceBase>> {
        const fs::path root = dir_override.empty() ? data_dir() : dir_override;
        const auto& packages = data_packages();
        const std::string key = face_base_key(packages);
        const fs::path cache_dir = root / "heads" / key;

        if (auto cached = scene3d::read_face_base(cache_dir);
            cached && cached.value()->key == key) {
            return cached;
        }

        const DataPackage* ict_pkg = nullptr;
        const DataPackage* mhr_pkg = nullptr;
        for (const DataPackage& pkg : packages) {
            if (pkg.download.name == "ict-facekit-light") {
                ict_pkg = &pkg;
            } else if (pkg.download.name == "momentum-human-rig") {
                mhr_pkg = &pkg;
            }
        }
        if (ict_pkg == nullptr || mhr_pkg == nullptr) {
            return make_error(ErrorCode::NotFound, std::string(scene3d::kFaceDataMissing));
        }

        const auto ict_path = installed_data(*ict_pkg, root);
        const auto mhr_path = installed_data(*mhr_pkg, root);
        if (!ict_path || !mhr_path) {
            return make_error(ErrorCode::NotFound, std::string(scene3d::kFaceDataMissing));
        }

        const auto ict = scene3d::read_ict(*ict_path, fs_reader);
        if (!ict) {
            return ict.error();
        }
        const auto mhr = scene3d::read_mhr(*mhr_path, fs_reader);
        if (!mhr) {
            return mhr.error();
        }
        auto built = scene3d::build_face_base(ict.value(), mhr.value());
        if (!built) {
            return built.error();
        }
        built.value().key = key;
        if (const auto written = scene3d::write_face_base(built.value(), cache_dir); !written) {
            return written.error();
        }
        return std::make_shared<const scene3d::FaceBase>(std::move(built).value());
    };
}

scene3d::PaintedSkinCacheHook installed_painted_skin_cache(const fs::path& dir_override) {
    return [dir_override](std::string_view key,
                          const std::function<Result<world::PaintedSkin>()>& paint)
               -> Result<std::optional<world::PaintedSkin>> {
        const fs::path root = dir_override.empty() ? data_dir() : dir_override;
        const fs::path skin_root = root / "skin";
        const fs::path folder = skin_root / std::string(key);
        constexpr std::array<std::string_view, 5> kNames{
            "albedo.png", "normal.png", "roughness.png", "cavity.png", "scatter.png"};

        auto try_load = [&]() -> std::optional<world::PaintedSkin> {
            world::PaintedSkin loaded;
            std::array<render::Image*, 5> dst{&loaded.albedo, &loaded.normal, &loaded.roughness,
                                              &loaded.cavity, &loaded.scatter};
            for (std::size_t i = 0; i < kNames.size(); ++i) {
                auto bytes = platform::read_file((folder / std::string(kNames[i])).string());
                if (!bytes) {
                    return std::nullopt;
                }
                auto img = render::decode_image(bytes.value());
                if (!img) {
                    return std::nullopt;
                }
                *dst[i] = std::move(img).value();
            }
            const std::uint32_t w = loaded.albedo.width;
            const std::uint32_t h = loaded.albedo.height;
            if (w == 0U || h == 0U) {
                return std::nullopt;
            }
            for (const render::Image* im : dst) {
                if (im->width != w || im->height != h ||
                    im->pixels.size() != std::size_t{w} * h * 4U) {
                    return std::nullopt;
                }
            }
            return loaded;
        };

        if (auto cached = try_load()) {
            return cached;
        }
        auto painted = paint();
        if (!painted) {
            return painted.error();
        }
        if (auto mk = platform::create_directories(skin_root.string()); !mk) {
            return std::optional<world::PaintedSkin>(std::move(painted).value());
        }
        static std::atomic<std::uint64_t> seq{0};
#ifdef _WIN32
        const auto pid = static_cast<std::uint64_t>(_getpid());
#else
        const auto pid = static_cast<std::uint64_t>(getpid());
#endif
        const auto tid =
            static_cast<std::uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
        const auto stamp =
            static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        fs::path stage_dir;
        for (int attempt = 0; attempt < 64; ++attempt) {
            const std::string tag = ".partial-" + std::string(key) + "-" + std::to_string(pid) +
                                    "-" + std::to_string(tid) + "-" + std::to_string(stamp) + "-" +
                                    std::to_string(seq.fetch_add(1U, std::memory_order_relaxed));
            const fs::path cand = skin_root / tag;
            std::error_code ec;
            if (fs::create_directory(cand, ec) && !ec) {
                stage_dir = cand;
                break;
            }
        }
        if (stage_dir.empty()) {
            return std::optional<world::PaintedSkin>(std::move(painted).value());
        }
        struct CleanStage {
            fs::path path;
            bool active = true;
            ~CleanStage() {
                if (active && !path.empty()) {
                    std::error_code ec;
                    fs::remove_all(path, ec);
                }
            }
        } cleanup{stage_dir};

        const std::array<const render::Image*, 5> src{
            &painted.value().albedo, &painted.value().normal, &painted.value().roughness,
            &painted.value().cavity, &painted.value().scatter};
        for (std::size_t i = 0; i < kNames.size(); ++i) {
            auto png = render::encode_png(*src[i]);
            if (!png) {
                return std::optional<world::PaintedSkin>(std::move(painted).value());
            }
            const fs::path staged_file = stage_dir / std::string(kNames[i]);
            if (auto w = platform::write_file(staged_file.string(), png.value()); !w) {
                return std::optional<world::PaintedSkin>(std::move(painted).value());
            }
        }
        if (auto r = platform::rename_file(stage_dir.string(), folder.string()); r) {
            cleanup.active = false;
        } else {
            std::error_code exist_ec;
            if (fs::exists(folder, exist_ec) && !exist_ec && !try_load().has_value()) {
                const fs::path displaced =
                    skin_root / (".corrupt-" + std::string(key) + "-" + std::to_string(pid) + "-" +
                                 std::to_string(tid) + "-" + std::to_string(stamp) + "-" +
                                 std::to_string(seq.fetch_add(1U, std::memory_order_relaxed)));
                if (auto moved_old = platform::rename_file(folder.string(), displaced.string());
                    moved_old) {
                    if (auto r2 = platform::rename_file(stage_dir.string(), folder.string()); r2) {
                        cleanup.active = false;
                    }
                    std::error_code rm_ec;
                    fs::remove_all(displaced, rm_ec);
                }
            }
        }
        return std::optional<world::PaintedSkin>(std::move(painted).value());
    };
}

}
