#include "slash/history/settings.hpp"

#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"

#include <string>
#include <utility>

namespace slash::history {
namespace {

std::string join_path(std::string_view folder, std::string_view name) {
    std::string path(folder);
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path += '/';
    }
    path += name;
    return path;
}

Error setting_error(std::string_view pointer, std::string_view message) {
    return make_error(ErrorCode::InvalidArgument,
                      "project.json \"" + std::string(pointer) + "\" " + std::string(message));
}

} // namespace

Result<Settings> read_settings(std::string_view project_root) {
    Settings settings;
    const std::string path = join_path(project_root, "project.json");
    if (!platform::exists(path)) {
        settings.dir = ".slash/history";
        return settings;
    }
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        return make_error(ErrorCode::InvalidArgument,
                          "project.json is not valid JSON: " + parsed.error().message);
    }
    if (!parsed.value().is_object()) {
        settings.dir = ".slash/history";
        return settings;
    }
    const json::Value* history = parsed.value().find("history");
    if (history == nullptr) {
        settings.dir = ".slash/history";
        return settings;
    }
    if (!history->is_object()) {
        return setting_error("/history", "must be an object");
    }
    static constexpr std::string_view kKnown[] = {"mode",   "dir",    "ignore",
                                                  "max_mb", "server", "token_env"};
    for (const auto& [key, value] : history->as_object()) {
        bool known = false;
        for (const std::string_view name : kKnown) {
            if (key == name) {
                known = true;
                break;
            }
        }
        if (!known) {
            return make_error(ErrorCode::InvalidArgument,
                              "project.json has an unknown history setting at \"/history/" + key +
                                  "\"");
        }
    }

    if (const json::Value* mode = history->find("mode"); mode != nullptr) {
        if (!mode->is_string()) {
            return setting_error("/history/mode", "must be \"local\", \"shared\" or \"off\"");
        }
        const std::string& name = mode->as_string();
        if (name == "local") {
            settings.mode = Settings::Mode::Local;
        } else if (name == "shared") {
            settings.mode = Settings::Mode::Shared;
        } else if (name == "off") {
            settings.mode = Settings::Mode::Off;
        } else {
            return setting_error("/history/mode", "must be \"local\", \"shared\" or \"off\"");
        }
    }
    settings.dir = settings.mode == Settings::Mode::Shared ? "history" : ".slash/history";
    if (const json::Value* dir = history->find("dir"); dir != nullptr) {
        if (!dir->is_string()) {
            return setting_error("/history/dir", "must be a string");
        }
        settings.dir = dir->as_string();
    }
    if (const json::Value* ignore = history->find("ignore"); ignore != nullptr) {
        if (!ignore->is_array()) {
            return setting_error("/history/ignore", "must be an array of strings");
        }
        std::vector<std::string> patterns;
        for (const json::Value& item : ignore->as_array()) {
            if (!item.is_string()) {
                return setting_error("/history/ignore", "must be an array of strings");
            }
            patterns.push_back(item.as_string());
        }
        settings.ignore = std::move(patterns);
    }
    if (const json::Value* max_mb = history->find("max_mb"); max_mb != nullptr) {
        if (!max_mb->is_int() || max_mb->as_int() < 0) {
            return setting_error("/history/max_mb", "must be a non-negative integer");
        }
        settings.max_mb = max_mb->as_int();
    }
    if (const json::Value* server = history->find("server"); server != nullptr) {
        if (!server->is_string()) {
            return setting_error("/history/server", "must be a string");
        }
        settings.server = server->as_string();
    }
    if (const json::Value* token_env = history->find("token_env"); token_env != nullptr) {
        if (!token_env->is_string()) {
            return setting_error("/history/token_env", "must be a string");
        }
        settings.token_env = token_env->as_string();
    }
    return settings;
}

} // namespace slash::history
