// The scene panel's Scenes tab: the project's scenes, to check any of them at any time.
#include "slash/editor/editor.hpp"
#include "slash/platform/process.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"

#include <string>
#include <utility>

namespace slash::editor {

void Editor::show_scenes(bool shown) {
    scenes_shown_ = shown;
    if (shown) {
        assets_shown_ = false;
        // The files as they are now.
        scenes_dirty_ = true;
        scene_files_.clear();
        scenes_note_.clear();
        json::Value params;
        params["sections"] = json::Array{"scenes"};
        const command::Reply mapped = session_->call("project.map", params);
        if (!mapped.ok) {
            scenes_note_ = mapped.message;
        } else if (const json::Value* scenes = mapped.value.find("scenes");
                   scenes != nullptr && scenes->is_object()) {
            for (const auto& [path, about] : scenes->as_object()) {
                scene_files_.push_back(path);
            }
        }
        if (scene_files_.empty() && scenes_note_.empty()) {
            scenes_note_ = "The project has no .scene.json files yet";
        }
    }
    assets_dirty_ = true;
    sync_assets();
}

Result<std::string> Editor::open_scene_file(const std::string& path) {
    if (mode_ != Mode::Edit) {
        return make_error(ErrorCode::InvalidArgument, "stop the game before opening a scene");
    }
    if (attached_.empty() && !session_->unsaved()) {
        json::Value params;
        params["path"] = path;
        const command::Reply opened = run("scene.open", params);
        if (!opened.ok) {
            return make_error(ErrorCode::InvalidArgument, opened.message);
        }
        (void)select({});
        return std::string("here");
    }
    // In a window of its own: the agent's session keeps its scene, and unsaved edits stay.
    if (!window_opener_) {
        const std::string& root = session_->options().project_root;
        window_opener_ = [root](const std::string& scene) -> Result<void> {
            std::string cli = platform::environment_variable("SLASH_CLI");
            if (cli.empty()) {
                cli = platform::engine_program("slash-cli");
            }
            platform::ProcessOptions options;
            options.working_directory = root;
            // A window of its own, which stays open after this one closes.
            auto started = platform::start_detached({cli, "edit", scene}, options);
            if (!started) {
                return started.error();
            }
            return {};
        };
    }
    if (auto opened = window_opener_(path); !opened) {
        return opened.error();
    }
    note("opened " + path + " in a new window");
    return std::string("window");
}

void Editor::sync_scenes() {
    auto& ecs = world_.ecs();
    ecs.get<world::Widget>(world_.find("scenes_scroll")).visible = scenes_shown_;
    ecs.get<world::Widget>(world_.find("scenes_note")).visible = scenes_shown_;
    if (!scenes_shown_ || !scenes_dirty_) {
        return;
    }
    scenes_dirty_ = false;
    std::vector<entt::entity> rows;
    for (std::size_t i = 0; i < scene_files_.size(); ++i) {
        json::Value row;
        row["Button"]["text"] = scene_files_[i];
        row["Button"]["alignment"] = "left";
        row["Button"]["clip_text"] = true;
        row["Widget"]["focus_mode"] = "none";
        row["Widget"]["sizing_horizontal"] = "expand_fill";
        const entt::entity made = make("scene_file_" + std::to_string(i), row);
        auto& button = ecs.get<world::Button>(made);
        // The scene open now stands out.
        button.flat = scene_files_[i] != session_->scene_path();
        rows.push_back(made);
    }
    for (std::size_t i = scene_files_.size();; ++i) {
        const entt::entity gone = world_.find("scene_file_" + std::to_string(i));
        if (gone == entt::null) {
            break;
        }
        world_.destroy(gone);
    }
    set_children(world_.find("scenes_list"), rows);
    ecs.get<world::Label>(world_.find("scenes_note")).text =
        scenes_note_.empty()
            ? std::string(attached_.empty() ? "Opens here, or in a new window while the "
                                              "scene has unsaved edits"
                                            : "Opens in a new window: the agent keeps its "
                                              "scene")
            : scenes_note_;
}

} // namespace slash::editor
