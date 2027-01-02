#include "slash/npc/behavior_tree.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace {

using namespace slash;
using namespace slash::npc;

TEST_CASE(
    "BehaviorTree executes sequences, selectors, cooldowns, inverters, and blackboard state") {
    Blackboard bb;
    bb.set("ammo", std::int64_t{2});
    bb.set("target_visible", true);

    auto attack_seq = std::make_unique<BtSequenceNode>();
    attack_seq->add_child(std::make_unique<BtConditionNode>(
        [](const BtContext& ctx) { return ctx.blackboard->get_bool("target_visible"); }));
    attack_seq->add_child(std::make_unique<BtConditionNode>(
        [](const BtContext& ctx) { return ctx.blackboard->get_int("ammo") > 0; }));
    attack_seq->add_child(std::make_unique<BtCooldownNode>(
        1.0F, std::make_unique<BtActionNode>([](BtContext& ctx) {
            const std::int64_t ammo = ctx.blackboard->get_int("ammo");
            ctx.blackboard->set("ammo", ammo - 1);
            ctx.blackboard->set("last_action", std::string("shoot"));
            return BtStatus::Success;
        })));

    auto fallback_reload = std::make_unique<BtActionNode>([](BtContext& ctx) {
        ctx.blackboard->set("last_action", std::string("cover"));
        return BtStatus::Success;
    });

    auto root = std::make_unique<BtSelectorNode>();
    root->add_child(std::move(attack_seq));
    root->add_child(std::move(fallback_reload));

    BehaviorTree tree(std::move(root));
    CHECK(tree.tick(bb, 0.5F) == BtStatus::Success);
    CHECK(bb.get_int("ammo") == 1);
    CHECK(bb.get_string("last_action") == "shoot");

    CHECK(tree.tick(bb, 0.4F) == BtStatus::Success);
    CHECK(bb.get_int("ammo") == 1);
    CHECK(bb.get_string("last_action") == "cover");

    CHECK(tree.tick(bb, 0.6F) == BtStatus::Success);
    CHECK(bb.get_int("ammo") == 0);
    CHECK(bb.get_string("last_action") == "shoot");

    CHECK(tree.tick(bb, 1.5F) == BtStatus::Success);
    CHECK(bb.get_string("last_action") == "cover");
}

TEST_CASE(
    "UtilitySelector and StateTree choose actions with inertia and hierarchical transitions") {
    Blackboard bb;
    bb.set("health", 0.2F);
    bb.set("enemy_dist", 0.8F);

    UtilitySelector utility;
    utility.add_action(
        {.name = "attack",
         .considerations = {{"dist",
                             [](const Blackboard& b) { return 1.0F - b.get_float("enemy_dist"); },
                             1.0F}},
         .inertia_bonus = 0.05F});
    utility.add_action(
        {.name = "heal",
         .considerations = {{"low_hp",
                             [](const Blackboard& b) { return 1.0F - b.get_float("health"); },
                             1.0F}},
         .inertia_bonus = 0.1F});

    const auto choice = utility.select(bb, "attack");
    REQUIRE(choice.has_value());
    CHECK(choice->action_name == "heal");

    StateTree sm;
    StateNode combat;
    combat.name = "combat";
    combat.transitions = {
        {.target_state = "retreat",
         .condition = [](const Blackboard& b) { return b.get_float("health") < 0.25F; },
         .priority = 10}};
    StateNode chase;
    chase.name = "chase";
    chase.parent = "combat";
    StateNode retreat;
    retreat.name = "retreat";
    retreat.on_enter = [](Blackboard& b) { b.set("entered_retreat", true); };
    REQUIRE(sm.add_state(std::move(combat)));
    REQUIRE(sm.add_state(std::move(chase)));
    REQUIRE(sm.add_state(std::move(retreat)));

    REQUIRE(sm.set_initial_state("chase", bb));
    CHECK(sm.active_state() == "chase");
    sm.step(bb, 0.1F);
    CHECK(sm.active_state() == "retreat");
    CHECK(bb.get_bool("entered_retreat"));
}

TEST_CASE("PerceptionSystem tracks sight, LOS, hearing, damage, and memory decay; EQS ranks "
          "tactical cover") {
    PerceptionSystem perception;
    PerceptionAgent guard;
    guard.id = 1U;
    guard.position = {0.0F, 0.0F, 0.0F};
    guard.forward = {0.0F, 0.0F, -1.0F};
    guard.sight_range = 20.0F;
    guard.sight_half_fov_rad = 1.0F;
    guard.hearing_range = 15.0F;
    guard.memory_duration_sec = 2.0F;
    guard.team = 1U;
    perception.upsert_agent(guard);

    PerceptionAgent enemy;
    enemy.id = 2U;
    enemy.position = {0.0F, 0.0F, -10.0F};
    enemy.forward = {0.0F, 0.0F, 1.0F};
    enemy.team = 2U;
    perception.upsert_agent(enemy);

    perception.update(0.1F, [](const Vec3&, const Vec3&) { return false; });
    CHECK(perception.memories_for(1U).empty());

    perception.update(0.1F, [](const Vec3&, const Vec3&) { return true; });
    const auto seen = perception.strongest_threat(1U);
    REQUIRE(seen.has_value());
    CHECK(seen->target_id == 2U);
    CHECK(seen->kind == StimulusKind::Sight);
    CHECK(seen->currently_sensed);

    perception.update(2.5F, [](const Vec3&, const Vec3&) { return false; });
    CHECK(perception.memories_for(1U).empty());

    perception.report_sound(2U, {3.0F, 0.0F, 0.0F}, 1.0F, 2U);
    const auto heard = perception.strongest_threat(1U);
    REQUIRE(heard.has_value());
    CHECK(heard->kind == StimulusKind::Hearing);

    perception.report_damage(1U, 2U, {0.0F, 0.0F, -5.0F}, 1.5F);
    const auto dmg = perception.strongest_threat(1U);
    REQUIRE(dmg.has_value());
    CHECK(dmg->kind == StimulusKind::Damage);

    EnvironmentQuery eqs;
    const Vec3 threat_pos{0.0F, 0.0F, -10.0F};
    eqs.add_rule({.name = "avoid_close",
                  .evaluate =
                      [&](const Vec3& p) {
                          const double dx =
                              static_cast<double>(p.x) - static_cast<double>(threat_pos.x);
                          const double dz =
                              static_cast<double>(p.z) - static_cast<double>(threat_pos.z);
                          const auto d = static_cast<float>(std::sqrt(dx * dx + dz * dz));
                          return d > 12.0F ? d : 0.0F;
                      },
                  .weight = 1.0F,
                  .require_positive = true});

    const std::vector<Vec3> ring = EnvironmentQuery::generate_ring({0.0F, 0.0F, 0.0F}, 6.0F, 8U);
    REQUIRE(ring.size() == 8U);
    const std::vector<EqCandidate> ranked = eqs.evaluate(ring);
    REQUIRE(!ranked.empty());
    CHECK_FALSE(ranked.front().filtered_out);
    CHECK(ranked.front().position.z > 0.0F);

    const std::vector<Vec3> huge_grid =
        EnvironmentQuery::generate_grid({0.0F, 0.0F, 0.0F}, 1.0e30F, 0.002F);
    CHECK(huge_grid.size() == 129U * 129U);

    std::vector<std::unique_ptr<BtNode>> seq_children;
    seq_children.push_back(nullptr);
    seq_children.push_back(std::make_unique<BtInverterNode>(
        std::make_unique<BtConditionNode>([](const BtContext&) { return false; })));
    BehaviorTree bt(std::make_unique<BtSequenceNode>(std::move(seq_children)));
    Blackboard edge_bb;
    CHECK(bt.tick(edge_bb, 0.016F) == BtStatus::Success);
}

}
