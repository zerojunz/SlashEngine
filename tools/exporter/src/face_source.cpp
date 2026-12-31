#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/exporter/data.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/face_join.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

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

}
