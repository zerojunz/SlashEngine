#pragma once

#include "slash/core/result.hpp"
#include "slash/exporter/toolchains.hpp"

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

[[nodiscard]] std::filesystem::path data_dir();

[[nodiscard]] std::optional<std::filesystem::path> installed_data(const DataPackage& package,
                                                                  const std::filesystem::path& dir);

[[nodiscard]] Result<std::filesystem::path> install_data(const DataPackage& package,
                                                         const std::filesystem::path& dir,
                                                         const std::filesystem::path& log = {});

}
