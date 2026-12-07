#include "slash/server/attach.hpp"

#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace slash::server {
namespace {

// Commands that only look at the world run on the mirror, with no round trip; the panels read
// it every frame. The rest (edits, undo, play, input and builds) are the session's.
bool reads_only(const command::Command* command) {
    return command != nullptr && command->effect == command::Effect::Read &&
           std::ranges::all_of(command->capabilities, [](command::Capability capability) {
               return capability == command::Capability::Read;
           });
}

} // namespace

Attached::Attached(std::string project_root, command::work::SessionEntry entry, Endpoint editor)
    : project_root_(std::move(project_root)), entry_(std::move(entry)), editor_(std::move(editor)),
      follower_(project_root_, entry_.id) {}

Attached::~Attached() {
    // The session stops sending its commands here.
    if (local_ != nullptr) {
        local_->set_forward({});
    }
}

Result<std::unique_ptr<Attached>> Attached::find(std::string project_root, const std::string& id) {
    std::vector<command::work::SessionEntry> live = command::work::live_sessions(project_root);
    // Never this program's own session unless named: an editor serves itself to watchers too.
    if (id.empty()) {
        std::erase_if(live, [](const command::work::SessionEntry& entry) {
            return entry.pid == platform::process_id();
        });
    }
    const command::work::SessionEntry* found = nullptr;
    for (const command::work::SessionEntry& entry : live) {
        // Listed in the order they started: the last match is the newest.
        if (id.empty() ? !entry.edit_token.empty() : entry.id == id) {
            found = &entry;
        }
    }
    if (found == nullptr) {
        return make_error(ErrorCode::NotFound,
                          id.empty() ? std::string("no session in this project takes an editor; "
                                                   "start one (slash-mcp, slash-cli serve or "
                                                   "slash-cli run --serve) with project.json's "
                                                   "work.serve on")
                                     : "no live session is named " + id +
                                           "; slash-cli watch --list lists them");
    }
    std::optional<Endpoint> editor = endpoint_of(*found);
    if (!editor || found->edit_token.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "session " + found->id + " takes no editor: it serves only watchers");
    }
    editor->token = found->edit_token;
    return std::unique_ptr<Attached>(
        new Attached(std::move(project_root), *found, std::move(*editor)));
}

void Attached::install(command::Session& local) {
    local_ = &local;
    local.set_forward([this, &local](std::string_view name,
                                     const json::Value& params) -> std::optional<command::Reply> {
        if (name.starts_with("editor.") || reads_only(local.commands().find(name))) {
            return std::nullopt;
        }
        // A dry run of the editor's own command (editor.place) would edit the session for real.
        if (local.dry_running()) {
            return command::Reply::failure(command::code::kInvalidArgument,
                                           "dry runs aren't sent to the session the editor is "
                                           "attached to");
        }
        auto sent = call_session(editor_, entry_.id, name, params);
        if (!sent) {
            return command::Reply::failure(command::code::kInternalError, sent.error().message);
        }
        if (sent.value().ok && (name == "play" || name == "pause")) {
            playing_ = name == "play";
        }
        return std::move(sent).value();
    });
}

Attached::Update Attached::poll(command::Session& local, std::chrono::milliseconds refresh) {
    Follower::Update followed = follower_.poll(refresh);
    Update update;
    update.ended = followed.ended;
    for (const json::Value& line : followed.lines) {
        // The agent playing or pausing the game.
        const json::Value* name = line.find("command");
        if (name != nullptr && name->is_string() && line.find("error") == nullptr &&
            (name->as_string() == "play" || name->as_string() == "pause")) {
            playing_ = name->as_string() == "play";
        }
    }
    update.lines = std::move(followed.lines);
    if (followed.scene) {
        if (auto mirrored = local.mirror(*followed.scene); mirrored) {
            update.mirrored = true;
        } else {
            update.error = mirrored.error().message;
        }
    }
    return update;
}

} // namespace slash::server

namespace slash::server {
namespace {

// slash-cli, which opens the editor: SLASH_CLI, else the engine's own.
std::string find_cli() {
    if (std::string named = platform::environment_variable("SLASH_CLI"); !named.empty()) {
        return named;
    }
    return platform::engine_program("slash-cli");
}

} // namespace

void Work::add_editor_command(command::Registry& registry) {
    json::Value params;
    params["type"] = "object";
    params["additionalProperties"] = false;
    params["properties"] = json::Object{};
    registry.add({
        .name = "editor.open",
        .description =
            "Opens the editor window on this session for the person at this machine, as "
            "slash-cli edit --attach does: it shows the world as it is now and follows your "
            "commands as they land, and the person's edits come into this session as the "
            "editor client's, in the journal. Use it when the person asks to see or edit the "
            "game. Needs project.json's work.serve (on by default). Returns the session's "
            "id and whether the editor was already open.",
        .capabilities = {command::Capability::Read, command::Capability::Build},
        .effect = command::Effect::Read,
        .params = std::move(params),
        .handler =
            [this](command::Session& /*session*/, const json::Value& /*params*/) {
                if (watched_ == nullptr || watched_->entry().edit_token.empty()) {
                    return command::Reply::failure(
                        command::code::kInvalidArgument,
                        "this session serves no editor: project.json's work.serve is off");
                }
                json::Value out;
                out["session"] = watched_->entry().id;
                if (editor_ != 0 && platform::process_running(editor_)) {
                    out["already_open"] = true;
                    return command::Reply::success(std::move(out));
                }
                platform::ProcessOptions options;
                options.working_directory = project_root_;
                auto started = platform::start_detached(
                    {find_cli(), "edit", "--attach", watched_->entry().id}, options);
                if (!started) {
                    return command::Reply::failure(command::code::kInternalError,
                                                   "could not start slash-cli edit: " +
                                                       started.error().message);
                }
                editor_ = started.value();
                out["already_open"] = false;
                return command::Reply::success(std::move(out));
            },
    });
}

} // namespace slash::server
