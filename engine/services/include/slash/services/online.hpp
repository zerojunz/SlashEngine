#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::services {

enum class LobbyAccess : std::uint8_t {
    Public,
    InviteOnly,
};

struct LobbySpec {
    std::string bucket;
    int max_members = 4;
    LobbyAccess access = LobbyAccess::Public;
    bool voice = true;
    std::map<std::string, json::Value, std::less<>> attributes;

    friend bool operator==(const LobbySpec&, const LobbySpec&) = default;
};

struct LobbyMember {
    std::string id;
    std::string name;
    std::map<std::string, json::Value, std::less<>> attributes;
    bool talking = false;
    bool muted = false;

    friend bool operator==(const LobbyMember&, const LobbyMember&) = default;
};

struct Lobby {
    std::string id;
    std::string owner;
    std::string bucket;
    int max_members = 4;
    LobbyAccess access = LobbyAccess::Public;
    bool voice = true;
    std::map<std::string, json::Value, std::less<>> attributes;
    std::vector<LobbyMember> members;

    friend bool operator==(const Lobby&, const Lobby&) = default;
};

struct LobbyQuery {
    std::string bucket;
    std::map<std::string, json::Value, std::less<>> attributes;
    int max_results = 10;

    friend bool operator==(const LobbyQuery&, const LobbyQuery&) = default;
};

struct OnlineReport {
    enum class Kind : std::uint8_t {
        LoggedIn,
        LoginFailed,
        LobbyJoined,
        LobbyUpdated,
        LobbyLeft,
        LobbyFailed,
        LobbiesFound,
        SearchFailed,
        Talking,
    };
    Kind kind = Kind::LobbyJoined;
    Lobby lobby;
    std::vector<Lobby> lobbies;
    std::string lobby_id;
    std::string player_id;
    std::string name;
    std::string error;
    bool talking = false;
};

class OnlineReports {
public:
    void logged_in(std::string_view player_id, std::string_view name);
    void login_failed(std::string_view error);
    void lobby_joined(Lobby lobby);
    void lobby_updated(Lobby lobby);
    void lobby_left(std::string_view lobby_id, std::string_view why);
    void lobby_failed(std::string_view lobby_id, std::string_view error);
    void lobbies_found(std::vector<Lobby> lobbies);
    void search_failed(std::string_view error);
    void talking(std::string_view lobby_id, std::string_view player_id, bool talking);

    [[nodiscard]] std::vector<OnlineReport> take();

private:
    void add(OnlineReport report);

    std::mutex mutex_;
    std::vector<OnlineReport> queue_;
};

class OnlineBackend {
public:
    OnlineBackend() = default;
    OnlineBackend(const OnlineBackend&) = delete;
    OnlineBackend& operator=(const OnlineBackend&) = delete;
    OnlineBackend(OnlineBackend&&) = delete;
    OnlineBackend& operator=(OnlineBackend&&) = delete;
    virtual ~OnlineBackend() = default;

    [[nodiscard]] virtual std::string_view name() const = 0;
    virtual void start(const std::shared_ptr<OnlineReports>& reports) = 0;
    virtual void poll() {}

    virtual void create_lobby(const LobbySpec& spec) = 0;
    virtual void find_lobbies(const LobbyQuery& query) = 0;
    virtual void join_lobby(std::string_view lobby_id) = 0;
    virtual void leave_lobby(std::string_view lobby_id) = 0;
    virtual void set_lobby_attribute(std::string_view lobby_id, std::string_view key,
                                     const json::Value& value) = 0;
    virtual void set_member_attribute(std::string_view lobby_id, std::string_view key,
                                      const json::Value& value) = 0;
    virtual void kick(std::string_view lobby_id, std::string_view player_id) = 0;
    virtual void set_input_muted(std::string_view lobby_id, bool muted) = 0;
    virtual void set_player_muted(std::string_view lobby_id, std::string_view player_id,
                                  bool muted) = 0;
};

struct OnlineTestSettings {
    bool accept_login = true;
    std::string player = "Player";
    int ticks = 1;
    std::vector<Lobby> lobbies;
    std::vector<std::string> joiners;
    int join_ticks = 60;
    std::vector<std::string> talkers;

    friend bool operator==(const OnlineTestSettings&, const OnlineTestSettings&) = default;
};


enum class OnlineStatus : std::uint8_t { LoggedOut, LoggingIn, LoggedIn, Failed };
[[nodiscard]] std::string_view online_status_name(OnlineStatus status);
[[nodiscard]] std::string_view access_name(LobbyAccess access);
[[nodiscard]] std::optional<LobbyAccess> parse_access(std::string_view name);

namespace detail {
void install_online(world::World& world);
void set_online_backend(world::World& world, std::unique_ptr<OnlineBackend> backend);
}

void use_test_online(world::World& world, OnlineTestSettings settings = {});
[[nodiscard]] const OnlineTestSettings* online_test_settings(const world::World& world);

[[nodiscard]] OnlineStatus online_status(const world::World& world);
[[nodiscard]] std::string_view online_player_id(const world::World& world);
[[nodiscard]] std::string_view online_player_name(const world::World& world);

[[nodiscard]] Result<void> create_lobby(world::World& world, const LobbySpec& spec);
[[nodiscard]] Result<void> find_lobbies(world::World& world, const LobbyQuery& query);
[[nodiscard]] Result<void> join_lobby(world::World& world, std::string_view lobby_id);
[[nodiscard]] Result<void> leave_lobby(world::World& world, std::string_view lobby_id);
[[nodiscard]] Result<void> set_lobby_attribute(world::World& world, std::string_view lobby_id,
                                               std::string_view key, const json::Value& value);
[[nodiscard]] Result<void> set_member_attribute(world::World& world, std::string_view lobby_id,
                                                std::string_view key, const json::Value& value);
[[nodiscard]] Result<void> kick_member(world::World& world, std::string_view lobby_id,
                                       std::string_view player_id);
[[nodiscard]] Result<void> set_mic_muted(world::World& world, std::string_view lobby_id,
                                         bool muted);
[[nodiscard]] Result<void> set_player_muted(world::World& world, std::string_view lobby_id,
                                            std::string_view player_id, bool muted);

[[nodiscard]] std::span<const Lobby> lobbies(const world::World& world);
[[nodiscard]] const Lobby* lobby(const world::World& world, std::string_view lobby_id);
[[nodiscard]] std::span<const Lobby> found_lobbies(const world::World& world);

struct OnlineEvent {
    std::string kind;
    std::string id;
    json::Value data;
};
[[nodiscard]] std::span<const OnlineEvent> online_events(const world::World& world);

[[nodiscard]] json::Value lobby_json(const Lobby& lobby);
[[nodiscard]] json::Value online_state_json(const world::World& world);

}
