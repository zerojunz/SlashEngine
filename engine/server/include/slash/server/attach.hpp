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

namespace slash::server {

class Attached {
public:
    [[nodiscard]] static Result<std::unique_ptr<Attached>> find(std::string project_root,
                                                                const std::string& id = {});
    ~Attached();
    Attached(const Attached&) = delete;
    Attached& operator=(const Attached&) = delete;
    Attached(Attached&&) = delete;
    Attached& operator=(Attached&&) = delete;

    void install(command::Session& local);

    struct Update {
        std::vector<json::Value> lines;
        bool mirrored = false;
        bool ended = false;
        std::string error;
    };
    Update poll(command::Session& local,
                std::chrono::milliseconds refresh = std::chrono::milliseconds(250));

    [[nodiscard]] const command::work::SessionEntry& entry() const noexcept { return entry_; }
    [[nodiscard]] bool playing() const noexcept { return playing_; }

private:
    Attached(std::string project_root, command::work::SessionEntry entry, Endpoint editor);

    std::string project_root_;
    command::work::SessionEntry entry_;
    Endpoint editor_;
    Follower follower_;
    command::Session* local_ = nullptr;
    bool playing_ = false;
};

}
