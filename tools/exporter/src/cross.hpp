#pragma once


#include "steps.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace slash::exporter::detail {

struct CrossBuild {
    std::filesystem::path toolchain_file;
    std::string build_name;
    std::vector<std::pair<std::string, std::string>> environment;
    std::filesystem::path node;
    std::filesystem::path python;
};

bool prepare_cross(const std::string& platform, const std::string& arch,
                   const std::filesystem::path& work, const std::string& log_path,
                   CrossBuild& cross, Failure& failure);

}
