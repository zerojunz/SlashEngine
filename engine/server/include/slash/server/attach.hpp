#pragma once

#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/server/server.hpp"
#include "slash/server/watch.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <vector>

// The person's editor attached to another session (slash-cli edit --attach): an agent's slash-mcp,
// slash-cli serve or a running game, found in .slash/work/sessions.json. The editor keeps a session
// of its own that mirrors the other's world, and sends it every command but its own editor.*
// ones, through the other's watch server with its edit token. So the person and the agent edit
// one world: the agent sees the person's edits, journaled as the "editor" client's, and the
// editor shows the agent's as they land.
namespace slash::server {

class Attached {
public:
    // The session named id, or with "" the one that started last; it must be live and take
    // edits (serve, with an edit token).
    [[nodiscard]] static Result<std::unique_ptr<Attached>> find(std::string project_root,
                                                                const std::string& id = {});
    ~Attached();
    Attached(const Attached&) = delete;
    Attached& operator=(const Attached&) = delete;
    Attached(Attached&&) = delete;
    Attached& operator=(Attached&&) = delete;

    // Makes local send its commands to the session, but those named editor.*, which are the
    // editor's own, and those that only read the world (effect read, capability read only),
    // which read the mirror. Detaching (the destructor) has local run its commands itself again, on
    // the last world mirrored.
    void install(command::Session& local);

    struct Update {
        // Journal lines the session wrote since the last poll, everyone's, in order.
        std::vector<json::Value> lines;
        // The mirror was made again from the session's world.
        bool mirrored = false;
        // The session ended; the mirror keeps its last world.
        bool ended = false;
        // Why the session's world couldn't be mirrored, if it couldn't.
        std::string error;
    };
    // Mirrors the session's world into local when it changed: when the journal grew, and every
    // refresh otherwise, as a running game moves things with no command. The session answers
    // between its own commands, so the world comes with a later poll.
    Update poll(command::Session& local,
                std::chrono::milliseconds refresh = std::chrono::milliseconds(250));

    [[nodiscard]] const command::work::SessionEntry& entry() const noexcept { return entry_; }
    // Whether the session plays, as its last play and pause said.
    [[nodiscard]] bool playing() const noexcept { return playing_; }

private:
    Attached(std::string project_root, command::work::SessionEntry entry, Endpoint editor);

    std::string project_root_;
    command::work::SessionEntry entry_;
    Endpoint editor_; // the session's watch server, with the edit token
    Follower follower_;
    command::Session* local_ = nullptr;
    bool playing_ = false;
};

} // namespace slash::server
