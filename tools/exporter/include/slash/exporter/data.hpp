#pragma once

#include "slash/core/result.hpp"
#include "slash/exporter/toolchains.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/painted_face.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline constexpr std::string_view kDataDirVariable = "SLASH_DATA_DIR";

struct DataPackage {
    Toolchain download;
    std::string license;
    std::string license_file;
    std::string license_sha256;
    std::string notice;
    std::uint64_t size = 0;
};

[[nodiscard]] const std::vector<DataPackage>& data_packages();
void set_data_packages_for_test(std::vector<DataPackage> packages);

[[nodiscard]] std::filesystem::path data_dir();
void set_data_dir_for_test(std::filesystem::path dir);

[[nodiscard]] std::optional<std::filesystem::path> installed_data(const DataPackage& package,
                                                                  const std::filesystem::path& dir);

[[nodiscard]] Result<std::filesystem::path> install_data(const DataPackage& package,
                                                         const std::filesystem::path& dir,
                                                         const std::filesystem::path& log = {},
                                                         bool force = false);

[[nodiscard]] std::string face_base_key();
[[nodiscard]] std::string face_base_key(const std::vector<DataPackage>& packages);

[[nodiscard]] scene3d::FaceBaseSource
installed_face_base_source(const std::filesystem::path& dir = {});

[[nodiscard]] scene3d::PaintedSkinCacheHook
installed_painted_skin_cache(const std::filesystem::path& dir = {});

}
