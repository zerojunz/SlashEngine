#include "slash/command/services.hpp"

#include "slash/command/session.hpp"
#include "slash/core/text.hpp"
#include "slash/services/online.hpp"
#include "slash/services/services.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

constexpr std::int64_t kDefaultEvents = 10;
constexpr std::int64_t kMaxEvents = 256;
constexpr std::int64_t kMaxTicks = 3600;
constexpr std::int64_t kMaxScores = 25;
constexpr std::int64_t kMaxSteps = 10'000;
constexpr std::int64_t kMaxRivals = 100;

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
    return schema;
}

json::Value integer_property(std::string_view description, std::int64_t minimum,
                             std::int64_t maximum) {
    json::Value schema = property("integer", description);
    schema["minimum"] = minimum;
    schema["maximum"] = maximum;
    return schema;
}

json::Value enum_property(json::Array values, std::string_view description) {
    json::Value schema;
    schema["enum"] = std::move(values);
    schema["description"] = description;
    return schema;
}

json::Value name_property(std::string_view description) {
    json::Value schema = property("string", description);
    schema["minLength"] = 1;
    return schema;
}

json::Value params_schema(json::Object properties) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = std::move(properties);
    return schema;
}

json::Value object_property(json::Object properties, json::Array required,
                            std::string_view description) {
    json::Value schema = params_schema(std::move(properties));
    schema["required"] = std::move(required);
    schema["description"] = description;
    return schema;
}

Reply param_error(int error_code, std::string_view path, const std::string& message) {
    json::Value data;
    data["path"] = path;
    return Reply::failure(error_code, std::string(path) + ": " + message, std::move(data));
}

std::string escape_pointer(std::string_view key) {
    std::string out;
    for (const char c : key) {
        if (c == '~') {
            out += "~0";
        } else if (c == '/') {
            out += "~1";
        } else {
            out += c;
        }
    }
    return out;
}

Reply param_error(const Error& error, std::string_view path) {
    return param_error(Reply::failure(error).code, path, error.message);
}

services::PurchaseState parse_state(std::string_view name) {
    if (name == "pending") {
        return services::PurchaseState::Pending;
    }
    if (name == "cancelled") {
        return services::PurchaseState::Cancelled;
    }
    if (name == "failed") {
        return services::PurchaseState::Failed;
    }
    return services::PurchaseState::Purchased;
}

services::TimeSpan parse_span(std::string_view name) {
    if (name == "week") {
        return services::TimeSpan::Week;
    }
    if (name == "today") {
        return services::TimeSpan::Today;
    }
    return services::TimeSpan::AllTime;
}

services::Consent parse_consent(std::string_view name) {
    if (name == "granted") {
        return services::Consent::Granted;
    }
    if (name == "denied") {
        return services::Consent::Denied;
    }
    return services::Consent::Unknown;
}

json::Value test_json(const services::TestSettings& test) {
    json::Value out;
    out["fill"] = test.fill;
    out["load_ticks"] = test.load_ticks;
    out["show_ticks"] = test.show_ticks;
    out["watch_to_end"] = test.watch_to_end;
    out["purchase_ticks"] = test.purchase_ticks;
    out["outcome"] = services::state_name(test.outcome);
    out["error"] = test.error;
    json::Value prices = json::Object{};
    for (const auto& [id, price] : test.prices) {
        prices[id] = price;
    }
    out["prices"] = std::move(prices);
    out["accept_sign_in"] = test.accept_sign_in;
    out["player"] = test.player;
    out["games_ticks"] = test.games_ticks;
    json::Value scores = json::Object{};
    for (const auto& [leaderboard, entries] : test.scores) {
        json::Array list;
        for (const services::Score& entry : entries) {
            json::Value item;
            item["name"] = entry.name;
            item["score"] = entry.value;
            list.push_back(std::move(item));
        }
        scores[leaderboard] = std::move(list);
    }
    out["scores"] = std::move(scores);
    out["tracking"] = services::tracking_name(test.tracking);
    return out;
}

// A name in the game's list of achievements or leaderboards, or the error for a misspelled one
// at path.
template <typename Item>
std::optional<Reply> check_name(const std::vector<Item>& items, const std::string& name,
                                std::string_view what, const std::string& path) {
    std::vector<std::string_view> names;
    names.reserve(items.size());
    for (const Item& item : items) {
        if (item.name == name) {
            return std::nullopt;
        }
        names.emplace_back(item.name);
    }
    std::string message = "no " + std::string(what) + " \"" + name + "\"";
    if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
        message += "; did you mean \"" + std::string(hint) + "\"?";
    }
    return param_error(code::kNotFound, path, message);
}

// The games calls services.test makes as the game's code would, in this order.
std::optional<Reply> call_games(world::World& world, const json::Value& params) {
    if (const json::Value* sign = params.find("sign_in"); sign != nullptr && sign->as_bool()) {
        if (auto done = services::sign_in(world); !done) {
            return param_error(done.error(), "/sign_in");
        }
    }
    if (const json::Value* name = params.find("unlock"); name != nullptr) {
        if (auto done = services::unlock_achievement(world, name->as_string()); !done) {
            return param_error(done.error(), "/unlock");
        }
    }
    if (const json::Value* increment = params.find("increment"); increment != nullptr) {
        const json::Value* steps = increment->find("steps");
        if (auto done = services::increment_achievement(
                world, increment->find("achievement")->as_string(),
                steps != nullptr ? static_cast<int>(steps->as_int()) : 1);
            !done) {
            return param_error(done.error(), "/increment");
        }
    }
    if (const json::Value* submit = params.find("submit"); submit != nullptr) {
        if (auto done = services::submit_score(world, submit->find("leaderboard")->as_string(),
                                               submit->find("score")->as_int());
            !done) {
            return param_error(done.error(), "/submit");
        }
    }
    if (const json::Value* load = params.find("load_scores"); load != nullptr) {
        services::ScoreQuery query;
        if (const json::Value* time = load->find("time"); time != nullptr) {
            query.time = parse_span(time->as_string());
        }
        if (const json::Value* collection = load->find("collection");
            collection != nullptr && collection->as_string() == "friends") {
            query.collection = services::Collection::Friends;
        }
        if (const json::Value* count = load->find("count"); count != nullptr) {
            query.count = static_cast<int>(count->as_int());
        }
        if (auto done = services::load_scores(world, load->find("leaderboard")->as_string(), query);
            !done) {
            return param_error(done.error(), "/load_scores");
        }
    }
    if (const json::Value* show = params.find("show_achievements");
        show != nullptr && show->as_bool()) {
        if (auto done = services::show_achievements(world); !done) {
            return param_error(done.error(), "/show_achievements");
        }
    }
    if (const json::Value* name = params.find("show_leaderboards"); name != nullptr) {
        if (auto done = services::show_leaderboards(world, name->as_string()); !done) {
            return param_error(done.error(), "/show_leaderboards");
        }
    }
    return std::nullopt;
}

Reply services_state(Session& session, const json::Value& params) {
    const json::Value* events = params.find("events");
    const auto count =
        static_cast<std::size_t>(events != nullptr ? events->as_int() : kDefaultEvents);
    return Reply::success(services::state_json(session.world(), count));
}

Reply test_services(world::World& world, const json::Value& params) {
    const services::TestSettings* current = services::test_settings(world);
    if (current == nullptr) {
        return Reply::failure(code::kInvalidArgument,
                              "the services run on the game's backends, not the test backend");
    }
    const services::TestSettings before = *current;
    services::TestSettings test = before;
    if (const json::Value* fill = params.find("fill"); fill != nullptr) {
        test.fill = fill->as_bool();
    }
    for (const auto& [key, field] :
         std::array<std::pair<const char*, int services::TestSettings::*>, 4>{
             {{"load_ticks", &services::TestSettings::load_ticks},
              {"show_ticks", &services::TestSettings::show_ticks},
              {"purchase_ticks", &services::TestSettings::purchase_ticks},
              {"games_ticks", &services::TestSettings::games_ticks}}}) {
        if (const json::Value* ticks = params.find(key); ticks != nullptr) {
            test.*field = static_cast<int>(ticks->as_int());
        }
    }
    if (const json::Value* watch = params.find("watch_to_end"); watch != nullptr) {
        test.watch_to_end = watch->as_bool();
    }
    if (const json::Value* outcome = params.find("outcome"); outcome != nullptr) {
        test.outcome = parse_state(outcome->as_string());
    }
    if (const json::Value* error = params.find("error"); error != nullptr) {
        test.error = error->as_string();
    }
    if (const json::Value* prices = params.find("prices"); prices != nullptr) {
        const services::Settings* settings = services::settings(world);
        std::vector<std::string_view> ids;
        ids.reserve(settings->products.size());
        for (const services::Product& product : settings->products) {
            ids.emplace_back(product.id);
        }
        for (const auto& [id, price] : prices->as_object()) {
            if (services::product(world, id) == nullptr) {
                std::string message = "no product \"" + id + "\"";
                if (const std::string_view hint = closest_match(id, ids); !hint.empty()) {
                    message += "; did you mean \"" + std::string(hint) + "\"?";
                }
                return param_error(code::kNotFound, "/prices/" + escape_pointer(id), message);
            }
            test.prices.insert_or_assign(id, price.as_double());
        }
    }
    if (const json::Value* accept = params.find("accept_sign_in"); accept != nullptr) {
        test.accept_sign_in = accept->as_bool();
    }
    if (const json::Value* player = params.find("player"); player != nullptr) {
        test.player = player->as_string();
    }
    if (const json::Value* scores = params.find("scores"); scores != nullptr) {
        const services::Settings* settings = services::settings(world);
        for (const auto& [leaderboard, entries] : scores->as_object()) {
            if (auto bad = check_name(settings->leaderboards, leaderboard, "leaderboard",
                                      "/scores/" + escape_pointer(leaderboard))) {
                return std::move(*bad);
            }
            std::vector<services::Score> list;
            for (const json::Value& entry : entries.as_array()) {
                list.push_back({.rank = 0,
                                .player = {},
                                .name = entry.find("name")->as_string(),
                                .value = entry.find("score")->as_int()});
            }
            test.scores.insert_or_assign(leaderboard, std::move(list));
        }
    }
    const json::Value* tracking = params.find("tracking");
    if (tracking != nullptr) {
        const std::string& answer = tracking->as_string();
        test.tracking = services::TrackingStatus::Authorized;
        if (answer == "denied") {
            test.tracking = services::TrackingStatus::Denied;
        } else if (answer == "restricted") {
            test.tracking = services::TrackingStatus::Restricted;
        }
    }
    (void)services::set_test_settings(world, test);
    if (const json::Value* consent = params.find("consent"); consent != nullptr) {
        services::ConsentState state = services::consent(world);
        if (const json::Value* analytics = consent->find("analytics"); analytics != nullptr) {
            state.analytics = parse_consent(analytics->as_string());
        }
        if (const json::Value* ads = consent->find("personalized_ads"); ads != nullptr) {
            state.personalized_ads = parse_consent(ads->as_string());
        }
        services::set_consent(world, state);
    }
    if (const json::Value* outcome = params.find("complete_pending"); outcome != nullptr) {
        (void)services::complete_pending(world, parse_state(outcome->as_string()));
    }
    // As the game would call them, in this order.
    using Call = Result<void> (*)(world::World&, std::string_view);
    for (const auto& [key, call] :
         std::array<std::pair<const char*, Call>, 5>{{{"load", &services::load_ad},
                                                      {"show", &services::show_ad},
                                                      {"hide", &services::hide_ad},
                                                      {"buy", &services::buy},
                                                      {"finish", &services::finish}}}) {
        if (const json::Value* name = params.find(key); name != nullptr) {
            if (auto done = call(world, name->as_string()); !done) {
                return param_error(done.error(), "/" + std::string(key));
            }
        }
    }
    if (const json::Value* restore = params.find("restore");
        restore != nullptr && restore->as_bool()) {
        if (auto done = services::restore_purchases(world); !done) {
            return param_error(done.error(), "/restore");
        }
    }
    if (auto failed = call_games(world, params)) {
        return std::move(*failed);
    }
    if (tracking != nullptr) {
        (void)services::request_tracking(world);
    }
    json::Value out;
    out["tick"] = world.tick();
    if (test != before) {
        out["test"] = test_json(test);
    }
    return Reply::success(std::move(out));
}

Reply services_test(Session& session, const json::Value& params) {
    // The session snapshots only commands that change entities, so this one puts the services
    // back itself when part of it fails.
    world::World& world = session.world();
    const services::Snapshot before = services::save(world);
    Reply reply = test_services(world, params);
    if (!reply.ok) {
        services::restore(world, before);
    }
    return reply;
}

std::map<std::string, json::Value, std::less<>> attributes_of(const json::Value* value) {
    std::map<std::string, json::Value, std::less<>> out;
    if (value != nullptr) {
        for (const auto& [key, each] : value->as_object()) {
            out.insert_or_assign(key, each);
        }
    }
    return out;
}

json::Value online_test_json(const services::OnlineTestSettings& test) {
    json::Value out;
    out["accept_login"] = test.accept_login;
    out["player"] = test.player;
    out["ticks"] = test.ticks;
    json::Array hosted;
    for (const services::Lobby& lobby : test.lobbies) {
        json::Value item;
        item["bucket"] = lobby.bucket;
        item["max_members"] = lobby.max_members;
        item["voice"] = lobby.voice;
        json::Value attributes = json::Object{};
        for (const auto& [key, value] : lobby.attributes) {
            attributes[key] = value;
        }
        item["attributes"] = std::move(attributes);
        json::Array members;
        for (const services::LobbyMember& member : lobby.members) {
            members.emplace_back(member.name);
        }
        item["members"] = std::move(members);
        hosted.push_back(std::move(item));
    }
    out["lobbies"] = std::move(hosted);
    json::Array joiners;
    for (const std::string& name : test.joiners) {
        joiners.emplace_back(name);
    }
    out["joiners"] = std::move(joiners);
    out["join_ticks"] = test.join_ticks;
    json::Array talkers;
    for (const std::string& name : test.talkers) {
        talkers.emplace_back(name);
    }
    out["talkers"] = std::move(talkers);
    return out;
}

Reply online_state(Session& session, const json::Value& /*params*/) {
    json::Value out = services::online_state_json(session.world());
    if (const services::OnlineTestSettings* test = services::online_test_settings(session.world());
        test != nullptr) {
        out["test"] = online_test_json(*test);
    }
    return Reply::success(std::move(out));
}

std::vector<std::string> strings_of(const json::Value& value) {
    std::vector<std::string> out;
    for (const json::Value& each : value.as_array()) {
        out.push_back(each.as_string());
    }
    return out;
}

Reply online_test(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const services::OnlineTestSettings* current = services::online_test_settings(world);
    if (current == nullptr) {
        return Reply::failure(code::kInvalidArgument,
                              "the online service runs on the game's backend, not the test one");
    }
    const services::OnlineTestSettings before = *current;
    services::OnlineTestSettings test = before;
    if (const json::Value* accept = params.find("accept_login"); accept != nullptr) {
        test.accept_login = accept->as_bool();
    }
    if (const json::Value* player = params.find("player"); player != nullptr) {
        test.player = player->as_string();
    }
    if (const json::Value* ticks = params.find("ticks"); ticks != nullptr) {
        test.ticks = static_cast<int>(ticks->as_int());
    }
    if (const json::Value* hosted = params.find("lobbies"); hosted != nullptr) {
        test.lobbies.clear();
        std::size_t index = 0;
        for (const json::Value& each : hosted->as_array()) {
            services::Lobby lobby;
            if (const json::Value* bucket = each.find("bucket"); bucket != nullptr) {
                lobby.bucket = bucket->as_string();
            }
            if (const json::Value* max = each.find("max_members"); max != nullptr) {
                lobby.max_members = static_cast<int>(max->as_int());
            }
            if (const json::Value* voice = each.find("voice"); voice != nullptr) {
                lobby.voice = voice->as_bool();
            }
            lobby.attributes = attributes_of(each.find("attributes"));
            for (const std::string& name : strings_of(*each.find("members"))) {
                services::LobbyMember member;
                member.name = name;
                lobby.members.push_back(std::move(member));
            }
            if (static_cast<int>(lobby.members.size()) > lobby.max_members) {
                return param_error(code::kInvalidParams,
                                   "/lobbies/" + std::to_string(index) + "/members",
                                   "more members than max_members");
            }
            test.lobbies.push_back(std::move(lobby));
            ++index;
        }
    }
    if (const json::Value* joiners = params.find("joiners"); joiners != nullptr) {
        test.joiners = strings_of(*joiners);
    }
    if (const json::Value* ticks = params.find("join_ticks"); ticks != nullptr) {
        test.join_ticks = static_cast<int>(ticks->as_int());
    }
    if (const json::Value* talkers = params.find("talkers"); talkers != nullptr) {
        test.talkers = strings_of(*talkers);
    }
    const bool restarted = test != before;
    if (restarted) {
        // A new test service: the player logs in again, and requests wait for that.
        services::use_test_online(world, test);
    }
    // As the game would call them, in this order.
    const auto fail = [](const Error& error, std::string_view at) {
        return param_error(error, std::string(at));
    };
    if (const json::Value* create = params.find("create"); create != nullptr) {
        services::LobbySpec spec;
        if (const json::Value* bucket = create->find("bucket"); bucket != nullptr) {
            spec.bucket = bucket->as_string();
        }
        if (const json::Value* max = create->find("max_members"); max != nullptr) {
            spec.max_members = static_cast<int>(max->as_int());
        }
        if (const json::Value* access = create->find("access"); access != nullptr) {
            spec.access = services::parse_access(access->as_string()).value_or(spec.access);
        }
        if (const json::Value* voice = create->find("voice"); voice != nullptr) {
            spec.voice = voice->as_bool();
        }
        spec.attributes = attributes_of(create->find("attributes"));
        if (auto done = services::create_lobby(world, spec); !done) {
            return fail(done.error(), "/create");
        }
    }
    if (const json::Value* find = params.find("find"); find != nullptr) {
        services::LobbyQuery query;
        if (const json::Value* bucket = find->find("bucket"); bucket != nullptr) {
            query.bucket = bucket->as_string();
        }
        if (const json::Value* max = find->find("max_results"); max != nullptr) {
            query.max_results = static_cast<int>(max->as_int());
        }
        query.attributes = attributes_of(find->find("attributes"));
        if (auto done = services::find_lobbies(world, query); !done) {
            return fail(done.error(), "/find");
        }
    }
    if (const json::Value* join = params.find("join"); join != nullptr) {
        if (auto done = services::join_lobby(world, join->as_string()); !done) {
            return fail(done.error(), "/join");
        }
    }
    if (const json::Value* set = params.find("set"); set != nullptr) {
        const std::string& id = set->find("lobby")->as_string();
        const json::Value* member = set->find("member");
        const bool mine = member != nullptr && member->as_bool();
        for (const auto& [key, value] : set->find("attributes")->as_object()) {
            auto done = mine ? services::set_member_attribute(world, id, key, value)
                             : services::set_lobby_attribute(world, id, key, value);
            if (!done) {
                return fail(done.error(), "/set/attributes/" + escape_pointer(key));
            }
        }
    }
    if (const json::Value* kick = params.find("kick"); kick != nullptr) {
        if (auto done = services::kick_member(world, kick->find("lobby")->as_string(),
                                              kick->find("player")->as_string());
            !done) {
            return fail(done.error(), "/kick");
        }
    }
    if (const json::Value* mute = params.find("mute"); mute != nullptr) {
        const std::string& id = mute->find("lobby")->as_string();
        const json::Value* player = mute->find("player");
        const json::Value* muted = mute->find("muted");
        const bool on = muted == nullptr || muted->as_bool();
        auto done = player != nullptr
                        ? services::set_player_muted(world, id, player->as_string(), on)
                        : services::set_mic_muted(world, id, on);
        if (!done) {
            return fail(done.error(), "/mute");
        }
    }
    if (const json::Value* leave = params.find("leave"); leave != nullptr) {
        if (auto done = services::leave_lobby(world, leave->as_string()); !done) {
            return fail(done.error(), "/leave");
        }
    }
    json::Value out;
    out["tick"] = world.tick();
    if (restarted) {
        out["test"] = online_test_json(test);
    }
    return Reply::success(std::move(out));
}

} // namespace

void register_services_commands(Registry& registry) {
    using enum Capability;
    registry.add({
        .name = "services.state",
        .description =
            "Returns the services: backends, consent, each ad placement's status, products and "
            "prices, products owned, purchases unfinished (granted but not finished) and "
            "pending, the latest analytics events with whether each was sent, and sign-in, "
            "achievement progress and best scores.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"events", integer_property("How many of the latest analytics "
                                                             "events. Default: 10.",
                                                             0, kMaxEvents)}}),
        .handler = services_state,
    });

    json::Value prices = property("object", "Prices in US dollars by product ID. Default: 0.99.");
    prices["additionalProperties"]["type"] = "number";
    prices["additionalProperties"]["minimum"] = 0;
    json::Value consent = property("object", "Sets the player's consent, as the game's "
                                             "set_consent would.");
    consent["additionalProperties"] = false;
    consent["properties"]["analytics"] =
        enum_property({"unknown", "granted", "denied"}, "Analytics events are sent if granted.");
    consent["properties"]["personalized_ads"] =
        enum_property({"unknown", "granted", "denied"}, "Ads are personalized if granted.");
    json::Value score_entry = object_property({{"name", name_property("The player's name.")},
                                               {"score", property("integer", "Their best score.")}},
                                              {"name", "score"}, "Another player's score.");
    json::Value scores = property("object", "Other players' scores by leaderboard.");
    scores["additionalProperties"]["type"] = "array";
    scores["additionalProperties"]["maxItems"] = kMaxRivals;
    scores["additionalProperties"]["items"] = std::move(score_entry);
    json::Value increment =
        object_property({{"achievement", name_property("An incremental achievement.")},
                         {"steps", integer_property("Steps to add. Default: 1.", 1, kMaxSteps)}},
                        {"achievement"}, "Adds steps to an achievement.");
    json::Value submit = object_property({{"leaderboard", name_property("A leaderboard.")},
                                          {"score", property("integer", "The score.")}},
                                         {"leaderboard", "score"}, "Submits a score.");
    json::Value load_scores = object_property(
        {{"leaderboard", name_property("A leaderboard.")},
         {"time", enum_property({"all_time", "week", "today"}, "Default: all_time.")},
         {"collection", enum_property({"global", "friends"}, "Default: global.")},
         {"count", integer_property("Default: 10.", 1, kMaxScores)}},
        {"leaderboard"}, "Loads a leaderboard's best scores.");
    json::Value show_leaderboards = property("string", "A leaderboard to show, or \"\" for all.");
    registry.add({
        .name = "services.test",
        .description =
            "Sets how the test backend loads ads, ends purchases, signs in and ranks scores, and "
            "calls the services as the game's code would (load, show, buy, finish, restore, "
            "sign_in, unlock, submit and the rest). Events arrive at the next tick, which it "
            "returns, with all the settings if any changed.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({
            {"fill", property("boolean", "Ads load; false fails them with \"no fill\".")},
            {"load_ticks", integer_property("Ticks an ad takes to load.", 1, kMaxTicks)},
            {"show_ticks",
             integer_property("Ticks an interstitial or rewarded ad shows.", 1, kMaxTicks)},
            {"watch_to_end", property("boolean", "The player watches rewarded ads to the end.")},
            {"purchase_ticks", integer_property("Ticks a purchase takes.", 1, kMaxTicks)},
            {"outcome",
             enum_property({"purchased", "pending", "cancelled", "failed"}, "How purchases end.")},
            {"error", property("string", "A failed purchase's error.")},
            {"prices", std::move(prices)},
            {"consent", std::move(consent)},
            {"complete_pending",
             enum_property({"purchased", "cancelled", "failed"}, "Ends each pending purchase so.")},
            {"load", name_property("An ad placement to load.")},
            {"show", name_property("An ad placement to show.")},
            {"hide", name_property("A banner placement to hide.")},
            {"buy", name_property("A product to buy.")},
            {"finish", name_property("A purchase's transaction to finish, once granted.")},
            {"restore", property("boolean", "Restores purchases.")},
            {"accept_sign_in", property("boolean", "The player signs in; false fails sign-in.")},
            {"player", name_property("The test player's name.")},
            {"games_ticks",
             integer_property("Ticks signing in, a score and loading scores take.", 1, kMaxTicks)},
            {"scores", std::move(scores)},
            {"sign_in", property("boolean", "Signs the player in.")},
            {"unlock", name_property("An achievement to unlock.")},
            {"increment", std::move(increment)},
            {"submit", std::move(submit)},
            {"load_scores", std::move(load_scores)},
            {"show_achievements", property("boolean", "Shows the achievements screen.")},
            {"show_leaderboards", std::move(show_leaderboards)},
            {"tracking", enum_property({"authorized", "denied", "restricted"},
                                       "Asks Apple's tracking prompt, as request_tracking, and "
                                       "answers it so.")},
        }),
        .handler = services_test,
    });

    registry.add({
        .name = "online.state",
        .description = "Returns the online service: its backend, the player's login, the lobbies "
                       "the player is in with their members, attributes and who is talking, and "
                       "the lobbies the last search found.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({}),
        .handler = online_state,
    });
    json::Value attributes = property("object", "Attributes: strings, numbers or booleans.");
    attributes["additionalProperties"]["type"] = json::Array{"string", "number", "boolean"};
    json::Value set_attributes = property("object", "Attributes to set; null removes one.");
    set_attributes["additionalProperties"]["type"] =
        json::Array{"string", "number", "boolean", "null"};
    json::Value names = property("array", "Players' names.");
    names["items"] = name_property("A name.");
    json::Value hosted = property("array", "Lobbies other players host, which searches find.");
    hosted["items"] =
        object_property({{"bucket", property("string", "What players search by.")},
                         {"max_members", integer_property("Default: 4.", 1, 64)},
                         {"voice", property("boolean", "It has a voice room. Default: true.")},
                         {"attributes", attributes},
                         {"members", names}},
                        {"members"}, "A lobby; its first member owns it.");
    registry.add({
        .name = "online.test",
        .description =
            "Sets how the test online backend logs in, hosts lobbies and has players join and "
            "talk, and calls the online service as the game's code would (create, find, join, "
            "set, kick, mute, leave, in that order). Changed settings start a new test service "
            "that logs the player in again. Events arrive at later ticks; it returns the tick, "
            "with all the settings if any changed.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({
            {"accept_login", property("boolean", "The player logs in; false fails the login.")},
            {"player", name_property("The local player's name.")},
            {"ticks", integer_property("Ticks each request takes. Default: 1.", 1, kMaxTicks)},
            {"lobbies", std::move(hosted)},
            {"joiners", names},
            {"join_ticks",
             integer_property("Ticks between joiners arriving. Default: 60.", 1, kMaxTicks)},
            {"talkers", names},
            {"create", object_property({{"bucket", property("string", "What players search by.")},
                                        {"max_members", integer_property("Default: 4.", 1, 64)},
                                        {"access", enum_property({"public", "invite_only"},
                                                                 "Default: public.")},
                                        {"voice", property("boolean", "Default: true.")},
                                        {"attributes", attributes}},
                                       {}, "Creates a lobby the player owns.")},
            {"find", object_property({{"bucket", property("string", "The bucket to search.")},
                                      {"attributes", attributes},
                                      {"max_results", integer_property("Default: 10.", 1, 100)}},
                                     {}, "Finds public lobbies with room whose attributes match.")},
            {"join", name_property("A lobby to join, by ID.")},
            {"set",
             object_property({{"lobby", name_property("A lobby the player is in.")},
                              {"member", property("boolean", "Sets the player's own attributes "
                                                             "rather than the lobby's.")},
                              {"attributes", set_attributes}},
                             {"lobby", "attributes"}, "Sets attributes.")},
            {"kick", object_property({{"lobby", name_property("A lobby the player owns.")},
                                      {"player", name_property("The member's ID.")}},
                                     {"lobby", "player"}, "Removes a member.")},
            {"mute", object_property({{"lobby", name_property("A voice lobby.")},
                                      {"player", name_property("Another member's ID; without it "
                                                               "the player's microphone.")},
                                      {"muted", property("boolean", "Default: true.")}},
                                     {"lobby"}, "Mutes the microphone or another player.")},
            {"leave", name_property("A lobby to leave, by ID.")},
        }),
        .handler = online_test,
    });
}

} // namespace slash::command
