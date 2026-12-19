#pragma once

#include "common.hpp"

#include "slash/importer/import.hpp"

#include <string>

namespace slash::importer {

[[nodiscard]] Result<ImportPlan> plan_unity(const std::string& source, const std::string& prefix,
                                            bool copy_assets, const Existing& existing);

}
