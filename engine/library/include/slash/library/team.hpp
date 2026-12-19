#pragma once

#include "slash/ai/config.hpp"
#include "slash/ai/transport.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/library/library.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::library {

inline constexpr std::string_view kTeamVariable = "SLASH_LIBRARY_TEAM";

class Team {
public:
    virtual ~Team() = default;

    [[nodiscard]] virtual const std::string& where() const = 0;
    [[nodiscard]] virtual Result<std::vector<Record>> search(const Query& query) = 0;
    [[nodiscard]] virtual Result<std::optional<Record>> get(std::string_view id) = 0;
    [[nodiscard]] virtual Result<std::string> read(const Record& record) = 0;
    [[nodiscard]] virtual Result<std::optional<Record>> find_request(std::string_view key) = 0;
    [[nodiscard]] virtual Result<Record> put(std::string_view data, const Record& record,
                                             std::span<const std::string> requests) = 0;
    [[nodiscard]] virtual Result<std::optional<Record>>
    add_feedback(std::string_view id, const Feedback& feedback, bool once) = 0;
    [[nodiscard]] virtual Result<std::vector<std::string>>
    missing(std::span<const std::string> ids) = 0;
};

[[nodiscard]] Result<std::unique_ptr<Team>> folder_team(std::string dir);

struct ServerTeamOptions {
    std::string url; // http:// or https://, with no /v1/library
    std::string token;
    int timeout_seconds = 60;
    std::shared_ptr<ai::Transport> transport{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] std::unique_ptr<Team> server_team(ServerTeamOptions options);

struct TeamOptions {
    std::string project_root = ".";
    bool network = true;
    std::shared_ptr<ai::Transport> transport{}; // NOLINT(readability-redundant-member-init)
    std::function<std::string(const std::string& name)>
        environment{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] Result<std::unique_ptr<Team>> open_team(const ai::Config& config,
                                                      const TeamOptions& options = {});

struct TeamAnswer {
    int status = 200;
    json::Value body;
};

[[nodiscard]] TeamAnswer answer_team_request(const Library& library, std::string_view op,
                                             const json::Value& body);

struct TeamServerOptions {
    std::string host = "127.0.0.1";
    int port = 0;
    std::string token;
};

class TeamServer {
public:
    [[nodiscard]] static Result<std::unique_ptr<TeamServer>>
    start(std::string dir, const TeamServerOptions& options = {});
    ~TeamServer();

    TeamServer(const TeamServer&) = delete;
    TeamServer& operator=(const TeamServer&) = delete;
    TeamServer(TeamServer&&) = delete;
    TeamServer& operator=(TeamServer&&) = delete;

    [[nodiscard]] const std::string& url() const noexcept;
    [[nodiscard]] const std::string& token() const noexcept;

    void stop();

private:
    struct Impl;
    explicit TeamServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}
