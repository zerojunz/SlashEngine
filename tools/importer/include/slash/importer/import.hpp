#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <string>
#include <utility>
#include <vector>

namespace slash::importer {

struct ImportOptions {
    std::string source;
    std::string destination;
    std::string unpack_to{};     // NOLINT(readability-redundant-member-init)
    std::string assetripper{};   // NOLINT(readability-redundant-member-init)
    std::string unreal_editor{}; // NOLINT(readability-redundant-member-init)
};

struct ImportPlan {
    std::vector<std::pair<std::string, std::string>> files;
    json::Value report;
};

[[nodiscard]] Result<ImportPlan> plan_import(const ImportOptions& options);

[[nodiscard]] Result<ImportPlan> import_project(const ImportOptions& options);

}
