#pragma once

#include "common.hpp"

#include "slash/importer/import.hpp"

#include <map>
#include <optional>
#include <string>

namespace slash::importer {

using GodotFiles = std::map<std::string, std::string>;

[[nodiscard]] Result<ImportPlan> plan_godot(const std::string& source, const GodotFiles* unpacked,
                                            const std::string& prefix, bool copy_assets,
                                            const Existing& existing);

}
