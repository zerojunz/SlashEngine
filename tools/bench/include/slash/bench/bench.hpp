#pragma once

#include "slash/ai/provider.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::bench {

[[nodiscard]] std::int64_t estimate_tokens(std::string_view text);

[[nodiscard]] json::Value task_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_task(const json::Value& task);

struct Task {
    std::string name;
    std::string folder;
    json::Value spec;
};

[[nodiscard]] Result<std::vector<Task>> load_tasks(const std::string& folder,
                                                   std::span<const std::string> names = {});

using WithSession = std::function<void(const std::string& project_root,
                                       const std::function<void(command::Session&)>& use)>;

struct Options {
    std::vector<Task> tasks;
    std::string work;
    WithSession with_session;
};

[[nodiscard]] Result<json::Value> run(const Options& options);

struct Live {
    std::shared_ptr<ai::Provider> provider;
    int max_turns = 20;
    std::optional<std::int64_t> max_tokens;
};

[[nodiscard]] Result<json::Value> run_live(const Options& options, const Live& live);

[[nodiscard]] json::Array regressions(const json::Value& report, const json::Value& baseline,
                                      double tolerance);

[[nodiscard]] json::Value baseline_of(const json::Value& report);

}
