#pragma once


#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace slash::exporter {

inline constexpr std::string_view kIosDeploymentTarget = "14.0";

struct Simulator {
    std::string udid;
    std::string name;
    bool booted = false;
};

[[nodiscard]] std::optional<Simulator> pick_simulator(const json::Value& list);

struct CodesignIdentity {
    std::string hash;
    std::string name;
};

[[nodiscard]] Result<CodesignIdentity>
find_codesign_identity(std::string_view identities, std::string_view wanted, std::string_view team);

[[nodiscard]] bool profile_covers(std::string_view app_id, std::string_view team,
                                  std::string_view bundle_id);

}
