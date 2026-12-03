#include "slash/services/online.hpp"

#include "slash/core/log.hpp"
#include "slash/services/services.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace slash::services {

namespace {

constexpr std::string_view kTestPlayer = "test-player";
constexpr int kMaxMembers = 64;
constexpr std::size_t kMaxValueBytes = 256;
constexpr std::array<std::string_view, 4> kStatuses{"logged_out", "logging_in", "logged_in",
                                                    "failed"};
constexpr std::array<std::string_view, 2> kAccess{"public", "invite_only"};

// The game's view of the online service.
struct OnlineState {
    OnlineStatus status = OnlineStatus::LoggedOut;
    std::string player_id;
    std::string player_name;
    std::string login_error;
    std::vector<Lobby> lobbies;
    std::vector<Lobby> found;
    std::vector<OnlineEvent> events;
    bool test = false;
    OnlineTestSettings test_settings;
};

// Reports made with no backend, given at the next tick.
struct OnlineHolder {
    std::unique_ptr<OnlineBackend> backend;
    std::shared_ptr<OnlineReports> reports = std::make_shared<OnlineReports>();
};

OnlineState* state_of(world::World& world) {
    return world.ecs().ctx().find<OnlineState>();
}

const OnlineState* state_of(const world::World& world) {
    return world.ecs().ctx().find<OnlineState>();
}

// The test backend: an in-memory lobby service, ticked by poll.
class TestOnline final : public OnlineBackend {
public:
    explicit TestOnline(OnlineTestSettings settings) : settings_(std::move(settings)) {
        int next = 1;
        for (Lobby lobby : settings_.lobbies) {
            if (lobby.id.empty()) {
                lobby.id = "hosted-" + std::to_string(next);
            }
            ++next;
            int member = 1;
            for (LobbyMember& each : lobby.members) {
                if (each.id.empty()) {
                    each.id = "test-" + lobby.id + "-" + std::to_string(member);
                }
                ++member;
            }
            if (lobby.owner.empty() && !lobby.members.empty()) {
                lobby.owner = lobby.members.front().id;
            }
            store_.push_back(std::move(lobby));
        }
    }

    [[nodiscard]] std::string_view name() const override { return "test"; }

    // The test service logs the player in at once (use_test_online), so start reports nothing.
    void start(const std::shared_ptr<OnlineReports>& reports) override { reports_ = reports; }

    void poll() override {
        ++tick_;
        std::vector<std::function<void()>> now;
        const auto due = std::ranges::stable_partition(
            queue_, [&](const Queued& each) { return each.due > tick_; });
        for (Queued& each : due) {
            now.push_back(std::move(each.run));
        }
        queue_.erase(due.begin(), due.end());
        for (const auto& run : now) {
            run();
        }
    }

    void create_lobby(const LobbySpec& spec) override {
        later([this, spec] {
            Lobby lobby;
            lobby.id = "lobby-" + std::to_string(next_lobby_++);
            lobby.owner = std::string(kTestPlayer);
            lobby.bucket = spec.bucket;
            lobby.max_members = spec.max_members;
            lobby.access = spec.access;
            lobby.voice = spec.voice;
            lobby.attributes = spec.attributes;
            lobby.members.push_back(me());
            store_.push_back(lobby);
            reports_->lobby_joined(lobby);
            // Made-up players join one by one.
            int wait = 0;
            for (const std::string& joiner : settings_.joiners) {
                wait += std::max(settings_.join_ticks, 1);
                at(wait, [this, id = lobby.id, joiner] { arrive(id, joiner); });
            }
        });
    }

    void find_lobbies(const LobbyQuery& query) override {
        later([this, query] {
            std::vector<Lobby> found;
            for (const Lobby& lobby : store_) {
                if (static_cast<int>(found.size()) >= query.max_results) {
                    break;
                }
                if (lobby.access != LobbyAccess::Public || lobby.bucket != query.bucket ||
                    static_cast<int>(lobby.members.size()) >= lobby.max_members || has_me(lobby)) {
                    continue;
                }
                const bool matches = std::ranges::all_of(query.attributes, [&](const auto& want) {
                    const auto it = lobby.attributes.find(want.first);
                    return it != lobby.attributes.end() && it->second == want.second;
                });
                if (matches) {
                    found.push_back(lobby);
                }
            }
            reports_->lobbies_found(std::move(found));
        });
    }

    void join_lobby(std::string_view lobby_id) override {
        later([this, id = std::string(lobby_id)] {
            Lobby* lobby = find(id);
            if (lobby == nullptr) {
                reports_->lobby_failed(id, "no lobby has that ID");
                return;
            }
            if (static_cast<int>(lobby->members.size()) >= lobby->max_members) {
                reports_->lobby_failed(id, "the lobby is full");
                return;
            }
            if (!has_me(*lobby)) {
                lobby->members.push_back(me());
            }
            reports_->lobby_joined(seen(*lobby));
            talk(*lobby);
        });
    }

    void leave_lobby(std::string_view lobby_id) override {
        later([this, id = std::string(lobby_id)] {
            Lobby* lobby = find(id);
            if (lobby == nullptr) {
                reports_->lobby_left(id, "left");
                return;
            }
            std::erase_if(lobby->members,
                          [](const LobbyMember& each) { return each.id == kTestPlayer; });
            if (lobby->owner == kTestPlayer) {
                // The owner leaving closes a lobby the test service made for them.
                std::erase_if(store_, [&](const Lobby& each) { return each.id == id; });
            }
            reports_->lobby_left(id, "left");
        });
    }

    void set_lobby_attribute(std::string_view lobby_id, std::string_view key,
                             const json::Value& value) override {
        later([this, id = std::string(lobby_id), key = std::string(key), value] {
            Lobby* lobby = find(id);
            if (lobby == nullptr) {
                reports_->lobby_failed(id, "no lobby has that ID");
                return;
            }
            if (value.is_null()) {
                lobby->attributes.erase(key);
            } else {
                lobby->attributes[key] = value;
            }
            reports_->lobby_updated(seen(*lobby));
        });
    }

    void set_member_attribute(std::string_view lobby_id, std::string_view key,
                              const json::Value& value) override {
        later([this, id = std::string(lobby_id), key = std::string(key), value] {
            change_me(id, [&](LobbyMember& member) {
                if (value.is_null()) {
                    member.attributes.erase(key);
                } else {
                    member.attributes[key] = value;
                }
            });
        });
    }

    void kick(std::string_view lobby_id, std::string_view player_id) override {
        later([this, id = std::string(lobby_id), player = std::string(player_id)] {
            Lobby* lobby = find(id);
            if (lobby == nullptr) {
                reports_->lobby_failed(id, "no lobby has that ID");
                return;
            }
            std::erase_if(lobby->members,
                          [&](const LobbyMember& each) { return each.id == player; });
            reports_->lobby_updated(seen(*lobby));
        });
    }

    void set_input_muted(std::string_view lobby_id, bool muted) override {
        later([this, id = std::string(lobby_id), muted] {
            change_me(id, [&](LobbyMember& member) {
                member.muted = muted;
                member.talking = false;
            });
        });
    }

    void set_player_muted(std::string_view lobby_id, std::string_view player_id,
                          bool muted) override {
        later([this, id = std::string(lobby_id), player = std::string(player_id), muted] {
            Lobby* lobby = find(id);
            if (lobby == nullptr) {
                reports_->lobby_failed(id, "no lobby has that ID");
                return;
            }
            // Muting someone is the local player's own choice: the lobby the service keeps
            // doesn't change, only the copies reported to them.
            muted_[id + "/" + player] = muted;
            reports_->lobby_updated(seen(*lobby));
        });
    }

private:
    struct Queued {
        std::uint64_t due = 0;
        std::function<void()> run;
    };

    void at(int ticks, std::function<void()> run) {
        queue_.push_back({tick_ + static_cast<std::uint64_t>(std::max(ticks, 1)), std::move(run)});
    }

    void later(std::function<void()> run) { at(settings_.ticks, std::move(run)); }

    [[nodiscard]] LobbyMember me() const {
        LobbyMember member;
        member.id = std::string(kTestPlayer);
        member.name = settings_.player;
        return member;
    }

    // A lobby as the local player sees it, with the members they muted.
    [[nodiscard]] Lobby seen(const Lobby& lobby) const {
        Lobby out = lobby;
        for (LobbyMember& member : out.members) {
            const auto it = muted_.find(lobby.id + "/" + member.id);
            if (it != muted_.end()) {
                member.muted = it->second;
            }
        }
        return out;
    }

    static bool has_me(const Lobby& lobby) {
        return std::ranges::any_of(lobby.members,
                                   [](const LobbyMember& each) { return each.id == kTestPlayer; });
    }

    Lobby* find(std::string_view id) {
        const auto it = std::ranges::find(store_, id, &Lobby::id);
        return it != store_.end() ? &*it : nullptr;
    }

    template <typename F>
    void change_me(const std::string& id, F&& change) {
        Lobby* lobby = find(id);
        if (lobby == nullptr) {
            reports_->lobby_failed(id, "no lobby has that ID");
            return;
        }
        for (LobbyMember& member : lobby->members) {
            if (member.id == kTestPlayer) {
                change(member);
            }
        }
        reports_->lobby_updated(seen(*lobby));
    }

    // A made-up player joins a lobby the player made, if there is room.
    void arrive(const std::string& id, const std::string& name) {
        Lobby* lobby = find(id);
        if (lobby == nullptr || !has_me(*lobby) ||
            static_cast<int>(lobby->members.size()) >= lobby->max_members) {
            return;
        }
        LobbyMember member;
        member.id = "test-" + name;
        member.name = name;
        lobby->members.push_back(std::move(member));
        reports_->lobby_updated(seen(*lobby));
        talk(*lobby);
    }

    // Talkers in a voice lobby with the player start talking a tick later.
    void talk(const Lobby& lobby) {
        if (!lobby.voice) {
            return;
        }
        for (const LobbyMember& member : lobby.members) {
            if (std::ranges::find(settings_.talkers, member.name) == settings_.talkers.end() ||
                talking_.contains(lobby.id + "/" + member.id)) {
                continue;
            }
            talking_.insert(lobby.id + "/" + member.id);
            at(1, [this, id = lobby.id, player = member.id] {
                Lobby* still = find(id);
                if (still == nullptr || !has_me(*still)) {
                    return;
                }
                for (LobbyMember& each : still->members) {
                    if (each.id == player) {
                        each.talking = true;
                    }
                }
                reports_->talking(id, player, true);
            });
        }
    }

    OnlineTestSettings settings_;
    std::shared_ptr<OnlineReports> reports_ = std::make_shared<OnlineReports>();
    std::vector<Lobby> store_;
    std::vector<Queued> queue_;
    std::set<std::string, std::less<>> talking_;
    std::map<std::string, bool, std::less<>> muted_;
    std::uint64_t tick_ = 0;
    int next_lobby_ = 1;
};

OnlineHolder& holder_of(world::World& world) {
    return world.ecs().ctx().get<OnlineHolder>();
}

const OnlineHolder& holder_of(const world::World& world) {
    return world.ecs().ctx().get<OnlineHolder>();
}

Error not_installed() {
    return make_error(ErrorCode::InvalidArgument, "the services are not installed");
}

void emit(world::World& world, OnlineState& state, std::string kind, std::string id,
          json::Value data = json::Object{}) {
    world.emit(kind, id, data);
    state.events.push_back({std::move(kind), std::move(id), std::move(data)});
}

Lobby* joined(OnlineState& state, std::string_view id) {
    const auto it = std::ranges::find(state.lobbies, id, &Lobby::id);
    return it != state.lobbies.end() ? &*it : nullptr;
}

const LobbyMember* member_of(const Lobby& lobby, std::string_view id) {
    const auto it = std::ranges::find(lobby.members, id, &LobbyMember::id);
    return it != lobby.members.end() ? &*it : nullptr;
}

// Announces who joined and left between two views of a lobby.
void diff_members(world::World& world, OnlineState& state, const Lobby& before,
                  const Lobby& after) {
    for (const LobbyMember& member : after.members) {
        if (member_of(before, member.id) == nullptr && member.id != state.player_id) {
            json::Value data;
            data["player"] = member.id;
            data["name"] = member.name;
            emit(world, state, "member_joined", after.id, std::move(data));
        }
    }
    for (const LobbyMember& member : before.members) {
        if (member_of(after, member.id) == nullptr) {
            json::Value data;
            data["player"] = member.id;
            data["name"] = member.name;
            emit(world, state, "member_left", after.id, std::move(data));
        }
    }
}

void apply(world::World& world, OnlineState& state, OnlineReport& report) {
    using Kind = OnlineReport::Kind;
    switch (report.kind) {
    case Kind::LoggedIn: {
        state.status = OnlineStatus::LoggedIn;
        state.player_id = report.player_id;
        state.player_name = report.name;
        state.login_error.clear();
        json::Value data;
        data["name"] = report.name;
        emit(world, state, "online_logged_in", report.player_id, std::move(data));
        break;
    }
    case Kind::LoginFailed: {
        state.status = OnlineStatus::Failed;
        state.login_error = report.error;
        json::Value data;
        data["error"] = report.error;
        emit(world, state, "online_login_failed", "", std::move(data));
        break;
    }
    case Kind::LobbyJoined: {
        const std::string id = report.lobby.id;
        if (Lobby* known = joined(state, id); known != nullptr) {
            *known = std::move(report.lobby);
        } else {
            state.lobbies.push_back(std::move(report.lobby));
        }
        std::erase_if(state.found, [&](const Lobby& each) { return each.id == id; });
        const Lobby& lobby = *joined(state, id);
        json::Value data;
        data["owner"] = lobby.owner;
        data["members"] = static_cast<std::int64_t>(lobby.members.size());
        emit(world, state, "lobby_joined", id, std::move(data));
        break;
    }
    case Kind::LobbyUpdated: {
        Lobby* known = joined(state, report.lobby.id);
        if (known == nullptr) {
            break;
        }
        const Lobby before = *known;
        *known = std::move(report.lobby);
        if (member_of(*known, state.player_id) == nullptr && !state.player_id.empty()) {
            // The owner removed the player.
            const std::string id = known->id;
            std::erase_if(state.lobbies, [&](const Lobby& each) { return each.id == id; });
            json::Value data;
            data["why"] = "kicked";
            emit(world, state, "lobby_left", id, std::move(data));
            break;
        }
        diff_members(world, state, before, *known);
        emit(world, state, "lobby_updated", known->id);
        break;
    }
    case Kind::LobbyLeft: {
        std::erase_if(state.lobbies, [&](const Lobby& each) { return each.id == report.lobby_id; });
        json::Value data;
        data["why"] = report.error.empty() ? std::string("left") : report.error;
        emit(world, state, "lobby_left", report.lobby_id, std::move(data));
        break;
    }
    case Kind::LobbyFailed: {
        json::Value data;
        data["error"] = report.error;
        emit(world, state, "lobby_failed", report.lobby_id, std::move(data));
        break;
    }
    case Kind::LobbiesFound: {
        state.found = std::move(report.lobbies);
        json::Array ids;
        for (const Lobby& lobby : state.found) {
            ids.emplace_back(lobby.id);
        }
        json::Value data;
        data["lobbies"] = std::move(ids);
        emit(world, state, "lobbies_found", "", std::move(data));
        break;
    }
    case Kind::SearchFailed: {
        json::Value data;
        data["error"] = report.error;
        emit(world, state, "lobby_search_failed", "", std::move(data));
        break;
    }
    case Kind::Talking: {
        Lobby* known = joined(state, report.lobby_id);
        if (known == nullptr) {
            break;
        }
        for (LobbyMember& member : known->members) {
            if (member.id == report.player_id) {
                member.talking = report.talking;
            }
        }
        json::Value data;
        data["player"] = report.player_id;
        data["talking"] = report.talking;
        emit(world, state, "voice_talking", report.lobby_id, std::move(data));
        break;
    }
    }
}

void run(world::World& world) {
    OnlineState* state = state_of(world);
    if (state == nullptr) {
        return;
    }
    state->events.clear();
    OnlineHolder& holder = holder_of(world);
    if (holder.backend) {
        holder.backend->poll();
    }
    for (OnlineReport& report : holder.reports->take()) {
        apply(world, *state, report);
    }
}

void begin(world::World& world, OnlineState& state, std::unique_ptr<OnlineBackend> backend) {
    OnlineHolder& holder = holder_of(world);
    holder.backend = std::move(backend);
    holder.reports = std::make_shared<OnlineReports>();
    state.lobbies.clear();
    state.found.clear();
    state.player_id.clear();
    state.player_name.clear();
    state.login_error.clear();
    if (holder.backend) {
        state.status = OnlineStatus::LoggingIn;
        holder.backend->start(holder.reports);
    } else {
        state.status = OnlineStatus::LoggedOut;
    }
}

// Runs the test service, with the player logged in at once (or refused), so sessions see no
// login events.
void begin_test(world::World& world, OnlineState& state) {
    begin(world, state, std::make_unique<TestOnline>(state.test_settings));
    if (state.test_settings.accept_login) {
        state.status = OnlineStatus::LoggedIn;
        state.player_id = std::string(kTestPlayer);
        state.player_name = state.test_settings.player;
    } else {
        state.status = OnlineStatus::Failed;
        state.login_error = "the test service refused the login";
    }
}

// The backend to send a request to, once the player is logged in.
Result<OnlineBackend*> ready(world::World& world) {
    const OnlineState* state = state_of(world);
    if (state == nullptr) {
        return not_installed();
    }
    OnlineBackend* backend = holder_of(world).backend.get();
    if (backend == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "no online backend");
    }
    if (state->status != OnlineStatus::LoggedIn) {
        return make_error(ErrorCode::InvalidArgument,
                          "the player isn't logged in to the online service");
    }
    return backend;
}

Result<void> check_value(std::string_view key, const json::Value& value, bool allow_null) {
    if (!valid_event_name(key)) {
        return make_error(ErrorCode::InvalidArgument,
                          "an attribute key starts with a letter and holds letters, digits and "
                          "'_', at most 40: \"" +
                              std::string(key) + "\"");
    }
    if (value.is_null() && allow_null) {
        return {};
    }
    if (value.is_string() && value.as_string().size() > kMaxValueBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "attribute \"" + std::string(key) + "\" is longer than 256 bytes");
    }
    if (!value.is_string() && !value.is_number() && !value.is_bool()) {
        return make_error(ErrorCode::InvalidArgument, "attribute \"" + std::string(key) +
                                                          "\" must be a string, number or boolean");
    }
    return {};
}

// The joined lobby a request is about, or why there is none.
Result<const Lobby*> in_lobby(const world::World& world, std::string_view id) {
    const OnlineState* state = state_of(world);
    const auto it = std::ranges::find(state->lobbies, id, &Lobby::id);
    if (it == state->lobbies.end()) {
        return make_error(ErrorCode::NotFound,
                          "the player isn't in lobby \"" + std::string(id) + "\"");
    }
    return &*it;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Reports

void OnlineReports::add(OnlineReport report) {
    const std::scoped_lock lock(mutex_);
    queue_.push_back(std::move(report));
}

namespace {

OnlineReport report_of(OnlineReport::Kind kind) {
    OnlineReport report;
    report.kind = kind;
    return report;
}

} // namespace

void OnlineReports::logged_in(std::string_view player_id, std::string_view name) {
    OnlineReport report = report_of(OnlineReport::Kind::LoggedIn);
    report.player_id = player_id;
    report.name = name;
    add(std::move(report));
}

void OnlineReports::login_failed(std::string_view error) {
    OnlineReport report = report_of(OnlineReport::Kind::LoginFailed);
    report.error = error;
    add(std::move(report));
}

void OnlineReports::lobby_joined(Lobby lobby) {
    OnlineReport report = report_of(OnlineReport::Kind::LobbyJoined);
    report.lobby = std::move(lobby);
    add(std::move(report));
}

void OnlineReports::lobby_updated(Lobby lobby) {
    OnlineReport report = report_of(OnlineReport::Kind::LobbyUpdated);
    report.lobby = std::move(lobby);
    add(std::move(report));
}

void OnlineReports::lobby_left(std::string_view lobby_id, std::string_view why) {
    OnlineReport report = report_of(OnlineReport::Kind::LobbyLeft);
    report.lobby_id = lobby_id;
    report.error = why;
    add(std::move(report));
}

void OnlineReports::lobby_failed(std::string_view lobby_id, std::string_view error) {
    OnlineReport report = report_of(OnlineReport::Kind::LobbyFailed);
    report.lobby_id = lobby_id;
    report.error = error;
    add(std::move(report));
}

void OnlineReports::lobbies_found(std::vector<Lobby> lobbies) {
    OnlineReport report = report_of(OnlineReport::Kind::LobbiesFound);
    report.lobbies = std::move(lobbies);
    add(std::move(report));
}

void OnlineReports::search_failed(std::string_view error) {
    OnlineReport report = report_of(OnlineReport::Kind::SearchFailed);
    report.error = error;
    add(std::move(report));
}

void OnlineReports::talking(std::string_view lobby_id, std::string_view player_id, bool talking) {
    OnlineReport report = report_of(OnlineReport::Kind::Talking);
    report.lobby_id = lobby_id;
    report.player_id = player_id;
    report.talking = talking;
    add(std::move(report));
}

std::vector<OnlineReport> OnlineReports::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(queue_, {});
}

// ---------------------------------------------------------------------------------------------
// Names

std::string_view online_status_name(OnlineStatus status) {
    return kStatuses[static_cast<std::size_t>(status)];
}

std::string_view access_name(LobbyAccess access) {
    return kAccess[static_cast<std::size_t>(access)];
}

std::optional<LobbyAccess> parse_access(std::string_view name) {
    for (std::size_t i = 0; i < kAccess.size(); ++i) {
        if (kAccess[i] == name) {
            return static_cast<LobbyAccess>(i);
        }
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// Worlds

namespace detail {

void install_online(world::World& world) {
    if (state_of(world) != nullptr) {
        return;
    }
    world.ecs().ctx().emplace<OnlineState>();
    world.ecs().ctx().emplace<OnlineHolder>();
    world.add_reset([](world::World& in_world) {
        OnlineState* state = state_of(in_world);
        if (state == nullptr) {
            return;
        }
        // A test service starts over; a real one keeps its login and lobbies.
        if (state->test) {
            begin_test(in_world, *state);
        }
        state->events.clear();
    });
    world.add_system(
        "online", [](world::World& in_world, double /*tick_seconds*/) { run(in_world); },
        {.doc = "Hands what the online backend reported about the player's login, lobbies and "
                "voice rooms to the game as events.",
         .priority = -799});
}

void set_online_backend(world::World& world, std::unique_ptr<OnlineBackend> backend) {
    OnlineState* state = state_of(world);
    if (state == nullptr) {
        return;
    }
    state->test = false;
    const std::string name = backend ? std::string(backend->name()) : std::string();
    begin(world, *state, std::move(backend));
    if (!name.empty()) {
        log::info("online backend started", {{"backend", name}});
    }
}

} // namespace detail

void use_test_online(world::World& world, OnlineTestSettings settings) {
    OnlineState* state = state_of(world);
    if (state == nullptr) {
        return;
    }
    state->test = true;
    state->test_settings = std::move(settings);
    begin_test(world, *state);
}

const OnlineTestSettings* online_test_settings(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr && state->test ? &state->test_settings : nullptr;
}

OnlineStatus online_status(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr ? state->status : OnlineStatus::LoggedOut;
}

std::string_view online_player_id(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr ? std::string_view(state->player_id) : std::string_view();
}

std::string_view online_player_name(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr ? std::string_view(state->player_name) : std::string_view();
}

Result<void> create_lobby(world::World& world, const LobbySpec& spec) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    if (spec.max_members < 1 || spec.max_members > kMaxMembers) {
        return make_error(ErrorCode::InvalidArgument, "max_members is from 1 to 64");
    }
    for (const auto& [key, value] : spec.attributes) {
        if (auto checked = check_value(key, value, false); !checked) {
            return checked.error();
        }
    }
    backend.value()->create_lobby(spec);
    return {};
}

Result<void> find_lobbies(world::World& world, const LobbyQuery& query) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    if (query.max_results < 1 || query.max_results > 100) {
        return make_error(ErrorCode::InvalidArgument, "max_results is from 1 to 100");
    }
    for (const auto& [key, value] : query.attributes) {
        if (auto checked = check_value(key, value, false); !checked) {
            return checked.error();
        }
    }
    backend.value()->find_lobbies(query);
    return {};
}

Result<void> join_lobby(world::World& world, std::string_view lobby_id) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    if (lobby_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "give the lobby's ID");
    }
    if (in_lobby(world, lobby_id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "the player is already in lobby \"" + std::string(lobby_id) + "\"");
    }
    backend.value()->join_lobby(lobby_id);
    return {};
}

Result<void> leave_lobby(world::World& world, std::string_view lobby_id) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    if (auto found = in_lobby(world, lobby_id); !found) {
        return found.error();
    }
    backend.value()->leave_lobby(lobby_id);
    return {};
}

Result<void> set_lobby_attribute(world::World& world, std::string_view lobby_id,
                                 std::string_view key, const json::Value& value) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    auto found = in_lobby(world, lobby_id);
    if (!found) {
        return found.error();
    }
    if (found.value()->owner != online_player_id(world)) {
        return make_error(ErrorCode::PermissionDenied,
                          "only the lobby's owner can change its attributes");
    }
    if (auto checked = check_value(key, value, true); !checked) {
        return checked.error();
    }
    backend.value()->set_lobby_attribute(lobby_id, key, value);
    return {};
}

Result<void> set_member_attribute(world::World& world, std::string_view lobby_id,
                                  std::string_view key, const json::Value& value) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    if (auto found = in_lobby(world, lobby_id); !found) {
        return found.error();
    }
    if (auto checked = check_value(key, value, true); !checked) {
        return checked.error();
    }
    backend.value()->set_member_attribute(lobby_id, key, value);
    return {};
}

Result<void> kick_member(world::World& world, std::string_view lobby_id,
                         std::string_view player_id) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    auto found = in_lobby(world, lobby_id);
    if (!found) {
        return found.error();
    }
    if (found.value()->owner != online_player_id(world)) {
        return make_error(ErrorCode::PermissionDenied, "only the lobby's owner can kick members");
    }
    if (player_id == online_player_id(world)) {
        return make_error(ErrorCode::InvalidArgument, "the owner can't kick themselves; leave");
    }
    if (member_of(*found.value(), player_id) == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "no member of the lobby has ID \"" + std::string(player_id) + "\"");
    }
    backend.value()->kick(lobby_id, player_id);
    return {};
}

Result<void> set_mic_muted(world::World& world, std::string_view lobby_id, bool muted) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    auto found = in_lobby(world, lobby_id);
    if (!found) {
        return found.error();
    }
    if (!found.value()->voice) {
        return make_error(ErrorCode::InvalidArgument, "the lobby has no voice room");
    }
    backend.value()->set_input_muted(lobby_id, muted);
    return {};
}

Result<void> set_player_muted(world::World& world, std::string_view lobby_id,
                              std::string_view player_id, bool muted) {
    auto backend = ready(world);
    if (!backend) {
        return backend.error();
    }
    auto found = in_lobby(world, lobby_id);
    if (!found) {
        return found.error();
    }
    if (!found.value()->voice) {
        return make_error(ErrorCode::InvalidArgument, "the lobby has no voice room");
    }
    if (member_of(*found.value(), player_id) == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "no member of the lobby has ID \"" + std::string(player_id) + "\"");
    }
    backend.value()->set_player_muted(lobby_id, player_id, muted);
    return {};
}

std::span<const Lobby> lobbies(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr ? std::span<const Lobby>(state->lobbies) : std::span<const Lobby>();
}

const Lobby* lobby(const world::World& world, std::string_view lobby_id) {
    for (const Lobby& each : lobbies(world)) {
        if (each.id == lobby_id) {
            return &each;
        }
    }
    return nullptr;
}

std::span<const Lobby> found_lobbies(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr ? std::span<const Lobby>(state->found) : std::span<const Lobby>();
}

std::span<const OnlineEvent> online_events(const world::World& world) {
    const OnlineState* state = state_of(world);
    return state != nullptr ? std::span<const OnlineEvent>(state->events)
                            : std::span<const OnlineEvent>();
}

json::Value lobby_json(const Lobby& lobby) {
    const auto attributes_json = [](const std::map<std::string, json::Value, std::less<>>& in) {
        json::Value out = json::Object{};
        for (const auto& [key, value] : in) {
            out[key] = value;
        }
        return out;
    };
    json::Value out;
    out["id"] = lobby.id;
    out["owner"] = lobby.owner;
    out["bucket"] = lobby.bucket;
    out["max_members"] = lobby.max_members;
    out["access"] = access_name(lobby.access);
    out["voice"] = lobby.voice;
    out["attributes"] = attributes_json(lobby.attributes);
    json::Array members;
    for (const LobbyMember& member : lobby.members) {
        json::Value item;
        item["id"] = member.id;
        item["name"] = member.name;
        if (!member.attributes.empty()) {
            item["attributes"] = attributes_json(member.attributes);
        }
        if (lobby.voice) {
            item["talking"] = member.talking;
            item["muted"] = member.muted;
        }
        members.push_back(std::move(item));
    }
    out["members"] = std::move(members);
    return out;
}

json::Value online_state_json(const world::World& world) {
    json::Value out;
    const OnlineState* state = state_of(world);
    if (state == nullptr) {
        out["backend"] = "none";
        return out;
    }
    const OnlineBackend* backend = holder_of(world).backend.get();
    out["backend"] = backend != nullptr ? std::string(backend->name()) : std::string("none");
    json::Value player;
    player["status"] = online_status_name(state->status);
    if (!state->player_id.empty()) {
        player["id"] = state->player_id;
        player["name"] = state->player_name;
    }
    if (!state->login_error.empty()) {
        player["error"] = state->login_error;
    }
    out["player"] = std::move(player);
    json::Array joined_lobbies;
    for (const Lobby& each : state->lobbies) {
        joined_lobbies.push_back(lobby_json(each));
    }
    out["lobbies"] = std::move(joined_lobbies);
    json::Array found;
    for (const Lobby& each : state->found) {
        found.push_back(lobby_json(each));
    }
    out["found"] = std::move(found);
    return out;
}

} // namespace slash::services
