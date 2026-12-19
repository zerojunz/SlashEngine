#pragma once

#include "common.hpp"

#include "slash/importer/import.hpp"

#include <filesystem>
#include <string>

namespace slash::importer {

[[nodiscard]] Result<ImportPlan>
plan_unreal(const std::filesystem::path& project, const std::string& prefix, bool copy_assets,
            const Existing& existing, const std::filesystem::path& work, const std::string& editor);

}
