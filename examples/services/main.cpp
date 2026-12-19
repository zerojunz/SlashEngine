
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/reflect.hpp"
#include "slash/services/services.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace game {

struct Wallet {
    int coins = 0;
    bool ads_removed = false;
};
SLASH_COMPONENT(Wallet, coins, ads_removed)

}

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace services = slash::services;
namespace ui = slash::ui;
namespace world = slash::world;

constexpr int kCoinsPerPurchase = 100;

void earn(world::World& game_world, game::Wallet& wallet, int coins, std::string_view source) {
    wallet.coins += coins;
    json::Value params;
    params["source"] = source;
    params["coins"] = coins;
    (void)services::log_event(game_world, "coins_earned", params);
}

void shop(world::World& game_world, double /*tick_seconds*/) {
    const entt::entity wallet_entity = game_world.find("coins");
    auto& wallet = game_world.ecs().get<game::Wallet>(wallet_entity);
    if (ui::was_pressed(game_world, game_world.find("watch_ad"))) {
        (void)services::show_ad(game_world, "bonus");
    }
    if (ui::was_pressed(game_world, game_world.find("buy_coins"))) {
        (void)services::buy(game_world, "coins_100");
    }
    for (const services::ServiceEvent& event : services::events(game_world)) {
        if (event.kind == "ad_rewarded") {
            earn(game_world, wallet, static_cast<int>(std::lround(event.reward.amount)), "ad");
        } else if (event.kind == "ad_loaded" && event.id == "footer" && !wallet.ads_removed) {
            (void)services::show_ad(game_world, "footer");
        } else if (event.kind == "purchase_completed") {
            if (event.id == "coins_100") {
                earn(game_world, wallet, kCoinsPerPurchase, "purchase");
            } else if (event.id == "remove_ads" && !wallet.ads_removed) {
                wallet.ads_removed = true;
                (void)services::hide_ad(game_world, "footer");
            }
            (void)services::finish(game_world, event.purchase.transaction);
        }
    }
    game_world.ecs().get<world::Label>(wallet_entity).text =
        std::to_string(wallet.coins) + " coins";
}

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    components.add<game::Wallet>()
        .set_doc("The player's coins, and whether they bought remove_ads.")
        .describe("coins", {.doc = "Coins to spend."})
        .describe("ads_removed", {.doc = "No banner shows."});
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = ".";
    options.capture_logs = false;
    command::Session session(components, commands, options);
    world::World& w = session.world();
    w.add_system("shop", shop);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    w.ecs().emplace<game::Wallet>(w.find("coins"));
    call(session, "step", R"({"ticks": 2})");
    call(session, "services.state", R"({"events": 0})");

    call(session, "ui.press", R"({"id": "watch_ad"})");
    call(session, "step", R"({"ticks": 3})");
    call(session, "entity.get",
         R"({"id": "coins", "components": ["Wallet", "Label"], "omit_defaults": true})");
    call(session, "services.state", R"({"events": 1})");

    call(session, "services.test", R"({"consent": {"analytics": "granted"}})");
    call(session, "ui.press", R"({"id": "buy_coins"})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "entity.get", R"({"id": "coins", "components": ["Wallet"]})");
    call(session, "services.state", R"({"events": 1})");

    call(session, "services.test", R"({"outcome": "pending", "buy": "remove_ads"})");
    call(session, "step", "{}");
    call(session, "services.state", R"({"events": 0})");
    call(session, "services.test", R"({"complete_pending": "purchased"})");
    call(session, "step", "{}");
    call(session, "entity.get", R"({"id": "coins", "components": ["Wallet"]})");
    call(session, "services.state", R"({"events": 0})");

    call(session, "services.test", R"({"outcome": "failed", "error": "card declined"})");
    call(session, "ui.press", R"({"id": "buy_coins"})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "entity.get", R"({"id": "coins", "components": ["Wallet"]})");

    call(session, "services.test", R"({"consent": {"personalized_ads": "granted"}})");
    call(session, "services.test", R"({"tracking": "denied"})");
    call(session, "step", "{}");
    call(session, "services.state", R"({"events": 0})");

    call(session, "services.test", R"({"show": "bnous"})");
    call(session, "services.test", R"({"buy": "remove_ads"})");
    return 0;
}
