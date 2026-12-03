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
} // namespace slash::world

// Online lobbies and voice chat behind one API, as Epic Online Services' Lobby and RTC
// interfaces and Steam's matchmaking: the player creates a lobby other players find by its
// bucket and attributes, or joins one, sees who is in it, and talks with them while voice is on.
// A backend does the work: an SDK package's glue code implements OnlineBackend over a vendor's
// SDK, Epic Online Services first, and registers it in services::Backends::online. Sessions use
// the test backend, an in-memory lobby service with made-up players. With no backend, every
// request fails with "no online backend".
namespace slash::services {

// Who may join a lobby, as EOS_ELobbyPermissionLevel.
enum class LobbyAccess : std::uint8_t {
    Public,     // anyone who finds it
    InviteOnly, // only players invited, or who know its ID
};

// A lobby to create.
struct LobbySpec {
    std::string bucket;  // what players search by, e.g. "deathmatch:eu"; "" for the default
    int max_members = 4; // 1 to 64
    LobbyAccess access = LobbyAccess::Public;
    bool voice = true; // a voice room for its members
    // What other players see and search by: strings, numbers and booleans.
    std::map<std::string, json::Value, std::less<>> attributes;

    friend bool operator==(const LobbySpec&, const LobbySpec&) = default;
};

struct LobbyMember {
    std::string id;   // the player's ID on the online service
    std::string name; // their display name
    std::map<std::string, json::Value, std::less<>> attributes;
    bool talking = false; // speaking in the lobby's voice room now
    bool muted = false;   // the local player muted them, or, for the local player, their mic

    friend bool operator==(const LobbyMember&, const LobbyMember&) = default;
};

struct Lobby {
    std::string id;
    std::string owner; // the member who owns it, by ID
    std::string bucket;
    int max_members = 4;
    LobbyAccess access = LobbyAccess::Public;
    bool voice = true;
    std::map<std::string, json::Value, std::less<>> attributes;
    std::vector<LobbyMember> members; // in the order they joined

    friend bool operator==(const Lobby&, const Lobby&) = default;
};

// What lobbies to find: those in bucket with room for the player whose attributes equal these.
struct LobbyQuery {
    std::string bucket;
    std::map<std::string, json::Value, std::less<>> attributes;
    int max_results = 10;

    friend bool operator==(const LobbyQuery&, const LobbyQuery&) = default;
};

// One thing an online backend reported.
struct OnlineReport {
    enum class Kind : std::uint8_t {
        LoggedIn,     // the local player, as player_id and name
        LoginFailed,  // error
        LobbyJoined,  // lobby: the player created or joined it
        LobbyUpdated, // lobby: its attributes or members changed
        LobbyLeft,    // lobby_id, error: why ("left", "kicked", "closed" or the service's)
        LobbyFailed,  // lobby_id (or ""), error: creating, joining or changing it failed
        LobbiesFound, // lobbies
        SearchFailed, // error
        Talking,      // lobby_id, player_id, talking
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

// Where an online backend reports, from any thread; the "online" system takes the reports at
// the start of the next tick.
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

// A vendor's lobby and voice service. Each call starts a request; the backend reports how it
// ended through the reports start gave it.
class OnlineBackend {
public:
    OnlineBackend() = default;
    OnlineBackend(const OnlineBackend&) = delete;
    OnlineBackend& operator=(const OnlineBackend&) = delete;
    OnlineBackend(OnlineBackend&&) = delete;
    OnlineBackend& operator=(OnlineBackend&&) = delete;
    virtual ~OnlineBackend() = default;

    [[nodiscard]] virtual std::string_view name() const = 0;
    // Called once, before anything else; logs the player in (logged_in or login_failed).
    virtual void start(const std::shared_ptr<OnlineReports>& reports) = 0;
    // Called each tick before the reports are taken, for SDKs that need ticking
    // (EOS_Platform_Tick).
    virtual void poll() {}

    virtual void create_lobby(const LobbySpec& spec) = 0;
    virtual void find_lobbies(const LobbyQuery& query) = 0;
    virtual void join_lobby(std::string_view lobby_id) = 0;
    virtual void leave_lobby(std::string_view lobby_id) = 0;
    // Sets (or, with null, removes) a lobby attribute; only its owner may.
    virtual void set_lobby_attribute(std::string_view lobby_id, std::string_view key,
                                     const json::Value& value) = 0;
    // Sets the local player's own attribute in the lobby.
    virtual void set_member_attribute(std::string_view lobby_id, std::string_view key,
                                      const json::Value& value) = 0;
    // Removes a member; only the owner may.
    virtual void kick(std::string_view lobby_id, std::string_view player_id) = 0;
    // Mutes the local player's microphone in a lobby's voice room.
    virtual void set_input_muted(std::string_view lobby_id, bool muted) = 0;
    // Mutes another player for the local player only.
    virtual void set_player_muted(std::string_view lobby_id, std::string_view player_id,
                                  bool muted) = 0;
};

// How the test backend behaves: an in-memory lobby service with made-up players.
struct OnlineTestSettings {
    bool accept_login = true;      // the player logs in; when false login fails
    std::string player = "Player"; // the local player's name; their ID is "test-player"
    int ticks = 1;                 // ticks each request takes
    // Lobbies other players host, which find_lobbies finds and join_lobby joins: each with its
    // bucket, attributes, max_members and members' names (the first owns it).
    std::vector<Lobby> lobbies;
    // Made-up players who join each lobby the player creates, one every join_ticks.
    std::vector<std::string> joiners;
    int join_ticks = 60;
    // Made-up players, by name, who start talking a tick after they are in a voice lobby with
    // the player.
    std::vector<std::string> talkers;

    friend bool operator==(const OnlineTestSettings&, const OnlineTestSettings&) = default;
};

// ---------------------------------------------------------------------------------------------
// Worlds

enum class OnlineStatus : std::uint8_t { LoggedOut, LoggingIn, LoggedIn, Failed };
[[nodiscard]] std::string_view online_status_name(OnlineStatus status);
[[nodiscard]] std::string_view access_name(LobbyAccess access);
[[nodiscard]] std::optional<LobbyAccess> parse_access(std::string_view name);

// services::install adds the online state and the "online" system (priority -799, after
// "services"), which hands each tick's reports to the game as events; set_backends starts
// Backends::online, and use_test_backend runs the test backend.
namespace detail {
void install_online(world::World& world);
void set_online_backend(world::World& world, std::unique_ptr<OnlineBackend> backend);
} // namespace detail

// Runs the online service on the test backend with these settings, logging the player in again.
void use_test_online(world::World& world, OnlineTestSettings settings = {});
[[nodiscard]] const OnlineTestSettings* online_test_settings(const world::World& world);

// The local player's login, their ID and name once logged in.
[[nodiscard]] OnlineStatus online_status(const world::World& world);
[[nodiscard]] std::string_view online_player_id(const world::World& world);
[[nodiscard]] std::string_view online_player_name(const world::World& world);

// Requests, which fail at once when the player isn't logged in or the request can't work, and
// otherwise end in an event at a later tick. A lobby's attribute keys are names as analytics
// events' (a letter, then letters, digits and '_', at most 40) and values strings of at most 256
// bytes, numbers or booleans.
[[nodiscard]] Result<void> create_lobby(world::World& world, const LobbySpec& spec);
[[nodiscard]] Result<void> find_lobbies(world::World& world, const LobbyQuery& query);
[[nodiscard]] Result<void> join_lobby(world::World& world, std::string_view lobby_id);
[[nodiscard]] Result<void> leave_lobby(world::World& world, std::string_view lobby_id);
// A null value removes the attribute. Only the lobby's owner may set its attributes.
[[nodiscard]] Result<void> set_lobby_attribute(world::World& world, std::string_view lobby_id,
                                               std::string_view key, const json::Value& value);
[[nodiscard]] Result<void> set_member_attribute(world::World& world, std::string_view lobby_id,
                                                std::string_view key, const json::Value& value);
[[nodiscard]] Result<void> kick_member(world::World& world, std::string_view lobby_id,
                                       std::string_view player_id);
// Mutes the local player's microphone in a lobby's voice room, or another player for them.
[[nodiscard]] Result<void> set_mic_muted(world::World& world, std::string_view lobby_id,
                                         bool muted);
[[nodiscard]] Result<void> set_player_muted(world::World& world, std::string_view lobby_id,
                                            std::string_view player_id, bool muted);

// The lobbies the player is in, in the order they joined, and those the last search found.
[[nodiscard]] std::span<const Lobby> lobbies(const world::World& world);
[[nodiscard]] const Lobby* lobby(const world::World& world, std::string_view lobby_id);
[[nodiscard]] std::span<const Lobby> found_lobbies(const world::World& world);

// What happened at a tick, also emitted as a world event of the same kind with the lobby or
// player as its ID:
//   online_logged_in         the player, by ID: {"name"}
//   online_login_failed      {"error"}
//   lobby_joined             a lobby the player created or joined: {"owner", "members"}
//   member_joined            a lobby, by ID: {"player", "name"}
//   member_left              {"player", "name"}
//   lobby_updated            its attributes or a member's changed
//   lobby_left               {"why"}: "left", "kicked", "closed" or the service's error
//   lobby_failed             a request about the lobby (or "" for create) failed: {"error"}
//   lobbies_found            {"lobbies": [IDs]}
//   lobby_search_failed      {"error"}
//   voice_talking            a lobby: {"player", "talking"}
struct OnlineEvent {
    std::string kind;
    std::string id;
    json::Value data;
};
[[nodiscard]] std::span<const OnlineEvent> online_events(const world::World& world);

[[nodiscard]] json::Value lobby_json(const Lobby& lobby);
// What online.state returns: the backend, the player's login, the lobbies they are in and the
// last search's.
[[nodiscard]] json::Value online_state_json(const world::World& world);

} // namespace slash::services
