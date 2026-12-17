#include "slash/history/open_scenes.hpp"

#include "paths.hpp"

#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <string>

namespace slash::history {
namespace {

using detail::join_path;

constexpr std::string_view kOpenFolder = ".slash/history-state/open";
constexpr std::string_view kJsonSuffix = ".json";

} // namespace

std::vector<OpenScene> open_scenes(std::string_view project_root) {
    const std::string folder =
        join_path(project_root.empty() ? std::string(".") : std::string(project_root), kOpenFolder);
    auto listed = platform::list_files(folder);
    if (!listed) {
        return {};
    }
    std::vector<OpenScene> out;
    for (const std::string& name : listed.value()) {
        if (name.find('/') != std::string::npos || !name.ends_with(kJsonSuffix)) {
            continue;
        }
        auto text = platform::read_file(join_path(folder, name));
        if (!text) {
            continue;
        }
        auto parsed = json::parse(text.value());
        if (!parsed || !parsed.value().is_object()) {
            continue;
        }
        const json::Value& value = parsed.value();
        const json::Value* client = value.find("client");
        const json::Value* scene = value.find("scene");
        const json::Value* pid = value.find("pid");
        if (client == nullptr || !client->is_string() || scene == nullptr || !scene->is_string() ||
            pid == nullptr || !pid->is_int()) {
            continue;
        }
        if (!platform::process_running(pid->as_int())) {
            continue;
        }
        OpenScene entry;
        entry.session = name.substr(0, name.size() - kJsonSuffix.size());
        entry.scene = scene->as_string();
        entry.client = client->as_string();
        entry.pid = pid->as_int();
        const json::Value* unsaved = value.find("unsaved");
        entry.unsaved = unsaved != nullptr && unsaved->is_bool() && unsaved->as_bool();
        out.push_back(std::move(entry));
    }
    std::sort(out.begin(), out.end(),
              [](const OpenScene& a, const OpenScene& b) { return a.session < b.session; });
    return out;
}

} // namespace slash::history
