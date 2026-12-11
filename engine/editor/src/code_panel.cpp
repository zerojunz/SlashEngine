// The code panel: the game's C++, saved with code.write, checked with build.check and swapped
// into the running world with gameplay.build.
#include "colors.hpp"

#include "slash/editor/editor.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace slash::editor {
namespace {

// Problems the panel lists under the text; the gutter marks them all.
constexpr std::size_t kListedProblems = 4;

constexpr Vec4 kWarningMark{1.0F, 0.8F, 0.35F, 1.0F};

std::string at_line(const CodeProblem& problem) {
    return problem.file + ":" + std::to_string(problem.line) + ":" +
           std::to_string(problem.column) + ": " + (problem.error ? "" : "warning: ") +
           problem.message;
}

} // namespace

const std::string& Editor::code_text() const {
    return world_.ecs().get<world::TextArea>(world_.find("code_text")).text;
}

bool Editor::code_dirty() const {
    return !code_path_.empty() && code_text() != code_saved_;
}

void Editor::set_code_text(std::string text) {
    world_.ecs().get<world::TextArea>(world_.find("code_text")).text = std::move(text);
}

void Editor::show_code(bool shown) {
    code_shown_ = shown;
    if (shown) {
        // The files as they are now.
        code_revision_ = ~std::uint64_t{0};
    }
    sync_code();
}

Result<void> Editor::open_code(const std::string& path, bool discard) {
    if (!discard && path != code_path_ && !code_path_.empty() && code_dirty()) {
        return make_error(ErrorCode::InvalidArgument,
                          code_path_ + " has unsaved changes: save them (Ctrl+S), or open " + path +
                              " again to drop them");
    }
    json::Value params;
    params["path"] = path;
    const command::Reply read = session_->call("code.read", params);
    if (!read.ok) {
        return make_error(ErrorCode::NotFound, read.message);
    }
    code_path_ = path;
    code_asked_.clear();
    code_conflict_.clear();
    code_saved_ = read.value.find("text")->as_string();
    auto& area = world_.ecs().get<world::TextArea>(world_.find("code_text"));
    area.text = code_saved_;
    area.caret_line = 0;
    area.caret_column = 0;
    area.scroll_vertical = 0.0;
    code_status_.clear();
    code_shown_ = true;
    sync_code();
    return {};
}

Result<void> Editor::save_code() {
    if (code_path_.empty()) {
        return make_error(ErrorCode::InvalidArgument, "no file is open in the code panel");
    }
    json::Value params;
    params["path"] = code_path_;
    // An agent may have changed the file since it was opened: say so once before writing over it.
    if (code_conflict_ != code_path_) {
        const command::Reply read = session_->call("code.read", params);
        const std::string on_disk =
            read.ok ? read.value.find("text")->as_string() : std::string("\x01gone");
        if (on_disk != code_saved_) {
            code_conflict_ = code_path_;
            code_status_ = read.ok ? "changed on disk since it was opened: save again to write "
                                     "over that change"
                                   : "gone from disk: save again to write it anew";
            return make_error(ErrorCode::InvalidArgument, code_status_);
        }
    }
    code_conflict_.clear();
    params["text"] = code_text();
    const command::Reply wrote = run("code.write", params);
    if (!wrote.ok) {
        code_status_ = wrote.message;
        return make_error(ErrorCode::InvalidArgument, wrote.message);
    }
    code_saved_ = code_text();
    check_code();
    return {};
}

void Editor::read_problems(const json::Value& from) {
    code_problems_.clear();
    for (const auto& [kind, error] : {std::pair{"errors", true}, std::pair{"warnings", false}}) {
        const json::Value* list = from.find(kind);
        if (list == nullptr || !list->is_array()) {
            continue;
        }
        for (const json::Value& item : list->as_array()) {
            const json::Value* file = item.find("file");
            const json::Value* line = item.find("line");
            const json::Value* column = item.find("column");
            const json::Value* message = item.find("message");
            code_problems_.push_back(
                {.file = file != nullptr && file->is_string() ? file->as_string() : std::string(),
                 .line =
                     line != nullptr && line->is_number() ? static_cast<int>(line->as_int()) : 0,
                 .column = column != nullptr && column->is_number()
                               ? static_cast<int>(column->as_int())
                               : 0,
                 .message = message != nullptr && message->is_string() ? message->as_string()
                                                                       : std::string(),
                 .error = error});
        }
    }
}

void Editor::check_code() {
    if (session_->commands().find("build.check") == nullptr) {
        code_problems_.clear();
        code_status_ = "Saved. This host can't compile: slash-cli edit and slash-mcp check and "
                       "reload code";
        sync_code();
        return;
    }
    const command::Reply checked = run("build.check", json::Object{});
    if (!checked.ok) {
        code_problems_.clear();
        code_status_ = checked.message;
        sync_code();
        return;
    }
    read_problems(checked.value);
    const bool compiles = std::none_of(code_problems_.begin(), code_problems_.end(),
                                       [](const CodeProblem& p) { return p.error; });
    if (!compiles) {
        code_status_.clear();
        sync_code();
        return;
    }
    // It compiles: swap it into the world as it runs.
    if (session_->commands().find("gameplay.build") == nullptr) {
        code_status_ = "Compiles";
        sync_code();
        return;
    }
    const command::Reply built = run("gameplay.build", json::Object{});
    if (built.ok) {
        code_status_ = "Compiles; swapped into the world";
    } else {
        read_problems(built.data);
        code_status_ = code_problems_.empty() ? built.message : std::string();
    }
    sync_code();
}

void Editor::sync_code() {
    auto& ecs = world_.ecs();
    ecs.get<world::Widget>(world_.find("code_panel")).visible = code_shown_;
    ecs.get<world::Widget>(world_.find("viewport")).visible = !code_shown_;
    auto& toggle = ecs.get<world::Button>(world_.find("code_toggle"));
    toggle.pressed = code_shown_;
    if (!code_shown_) {
        return;
    }

    // Each change to the world may have been to the code: an agent's or a prompt's code.edit.
    const std::uint64_t revision = session_->revision();
    if (revision != code_revision_) {
        code_revision_ = revision;
        const command::Reply listed = session_->call("code.list", json::Object{});
        std::vector<std::string> files;
        if (listed.ok) {
            for (const json::Value& file : listed.value.find("files")->as_array()) {
                files.push_back(file.find("path")->as_string());
            }
        }
        if (files != code_files_) {
            code_files_ = std::move(files);
            std::vector<entt::entity> rows;
            for (std::size_t i = 0; i < code_files_.size(); ++i) {
                json::Value row;
                row["Button"]["text"] = code_files_[i];
                row["Button"]["flat"] = true;
                row["Button"]["alignment"] = "left";
                row["Button"]["clip_text"] = true;
                row["Widget"]["focus_mode"] = "none";
                row["Widget"]["sizing_horizontal"] = "expand_fill";
                rows.push_back(make("code_file_" + std::to_string(i), row));
            }
            drop_from("code_file_", code_files_.size());
            set_children(world_.find("code_files"), rows);
        }
        // The open file changed under a panel with nothing unsaved: show it as it is now.
        if (!code_path_.empty() && !code_dirty()) {
            json::Value params;
            params["path"] = code_path_;
            const command::Reply read = session_->call("code.read", params);
            if (read.ok && read.value.find("text")->as_string() != code_saved_) {
                code_saved_ = read.value.find("text")->as_string();
                set_code_text(code_saved_);
            }
        }
    }
    for (std::size_t i = 0; i < code_files_.size(); ++i) {
        auto& button = ecs.get<world::Button>(world_.find("code_file_" + std::to_string(i)));
        button.flat = code_files_[i] != code_path_;
    }

    std::string title = code_path_.empty() ? std::string("No file open") : code_path_;
    if (code_dirty()) {
        title += " (unsaved)";
    }
    ecs.get<world::Label>(world_.find("code_title")).text = std::move(title);
    ecs.get<world::Button>(world_.find("code_save")).disabled = code_path_.empty();

    // The problems in the open file in the gutter, and the first few under the text.
    world::TextEditGutter marks{
        .name = "problems", .type = "string", .width = 16, .draw = true, .lines = {}};
    std::string listed;
    std::size_t shown = 0;
    for (const CodeProblem& problem : code_problems_) {
        if (problem.file == code_path_ && problem.line > 0) {
            marks.lines.push_back({.line = problem.line - 1,
                                   .text = "*",
                                   .icon = {},
                                   .color = problem.error ? kErrorColor : kWarningMark});
        }
        if (shown < kListedProblems) {
            listed += (listed.empty() ? "" : "\n") + at_line(problem);
            ++shown;
        }
    }
    if (code_problems_.size() > shown) {
        listed += "\n... " + std::to_string(code_problems_.size() - shown) + " more";
    }
    if (listed.empty()) {
        listed = code_status_;
    }
    auto& area = ecs.get<world::TextArea>(world_.find("code_text"));
    if (area.gutters.empty() || area.gutters.front() != marks) {
        area.gutters = {std::move(marks)};
    }
    ecs.get<world::Label>(world_.find("code_problems")).text = std::move(listed);
}

} // namespace slash::editor
