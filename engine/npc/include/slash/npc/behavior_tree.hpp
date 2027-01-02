#pragma once

#include "slash/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace slash::npc {

using BlackboardValue = std::variant<bool, std::int64_t, float, std::string, Vec3>;

class Blackboard {
public:
    void set(std::string key, BlackboardValue value);
    bool erase(std::string_view key);
    void clear() noexcept;

    [[nodiscard]] bool has(std::string_view key) const noexcept;
    [[nodiscard]] const BlackboardValue* find(std::string_view key) const noexcept;
    [[nodiscard]] bool get_bool(std::string_view key, bool fallback = false) const noexcept;
    [[nodiscard]] std::int64_t get_int(std::string_view key,
                                       std::int64_t fallback = 0) const noexcept;
    [[nodiscard]] float get_float(std::string_view key, float fallback = 0.0F) const noexcept;
    [[nodiscard]] std::string get_string(std::string_view key,
                                         std::string_view fallback = {}) const;
    [[nodiscard]] Vec3 get_vec3(std::string_view key,
                                Vec3 fallback = {0.0F, 0.0F, 0.0F}) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

private:
    struct TransparentStringHash {
        using is_transparent = void;
        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] std::size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    std::unordered_map<std::string, BlackboardValue, TransparentStringHash, std::equal_to<>>
        entries_;
};

enum class BtStatus : std::uint8_t { Running, Success, Failure };

struct BtContext {
    Blackboard* blackboard = nullptr;
    float dt = 0.0F;
    std::uint64_t tick = 0U;
};

class BtNode {
public:
    virtual ~BtNode() = default;
    [[nodiscard]] virtual BtStatus tick(BtContext& ctx) = 0;
    virtual void reset() noexcept {}
};

using BtActionFn = std::function<BtStatus(BtContext&)>;
using BtConditionFn = std::function<bool(const BtContext&)>;

class BtActionNode final : public BtNode {
public:
    explicit BtActionNode(BtActionFn fn);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;

private:
    BtActionFn fn_;
};

class BtConditionNode final : public BtNode {
public:
    explicit BtConditionNode(BtConditionFn fn);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;

private:
    BtConditionFn fn_;
};

class BtSequenceNode final : public BtNode {
public:
    explicit BtSequenceNode(std::vector<std::unique_ptr<BtNode>> children = {});
    void add_child(std::unique_ptr<BtNode> child);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;
    void reset() noexcept override;

private:
    std::vector<std::unique_ptr<BtNode>> children_;
    std::size_t running_index_ = 0U;
};

class BtSelectorNode final : public BtNode {
public:
    explicit BtSelectorNode(std::vector<std::unique_ptr<BtNode>> children = {});
    void add_child(std::unique_ptr<BtNode> child);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;
    void reset() noexcept override;

private:
    std::vector<std::unique_ptr<BtNode>> children_;
    std::size_t running_index_ = 0U;
};

enum class ParallelPolicy : std::uint8_t { RequireAll, RequireOne };

class BtParallelNode final : public BtNode {
public:
    BtParallelNode(ParallelPolicy success_policy, ParallelPolicy failure_policy,
                   std::vector<std::unique_ptr<BtNode>> children = {});
    void add_child(std::unique_ptr<BtNode> child);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;
    void reset() noexcept override;

private:
    ParallelPolicy success_policy_ = ParallelPolicy::RequireAll;
    ParallelPolicy failure_policy_ = ParallelPolicy::RequireOne;
    std::vector<std::unique_ptr<BtNode>> children_;
};

class BtInverterNode final : public BtNode {
public:
    explicit BtInverterNode(std::unique_ptr<BtNode> child);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;
    void reset() noexcept override;

private:
    std::unique_ptr<BtNode> child_;
};

class BtCooldownNode final : public BtNode {
public:
    BtCooldownNode(float cooldown_seconds, std::unique_ptr<BtNode> child);
    [[nodiscard]] BtStatus tick(BtContext& ctx) override;
    void reset() noexcept override;

private:
    float cooldown_seconds_ = 0.0F;
    float remaining_seconds_ = 0.0F;
    std::unique_ptr<BtNode> child_;
};

class BehaviorTree {
public:
    explicit BehaviorTree(std::unique_ptr<BtNode> root = nullptr);
    void set_root(std::unique_ptr<BtNode> root);
    [[nodiscard]] BtStatus tick(Blackboard& blackboard, float dt_seconds);
    void reset() noexcept;
    [[nodiscard]] std::uint64_t tick_count() const noexcept { return tick_count_; }

private:
    std::unique_ptr<BtNode> root_;
    std::uint64_t tick_count_ = 0U;
};

struct UtilityConsideration {
    std::string name;
    std::function<float(const Blackboard&)> score_fn;
    float weight = 1.0F;
};

struct UtilityAction {
    std::string name;
    std::vector<UtilityConsideration> considerations;
    float inertia_bonus = 0.0F;
};

struct UtilityChoice {
    std::string action_name;
    float score = 0.0F;
};

class UtilitySelector {
public:
    void add_action(UtilityAction action);
    [[nodiscard]] std::optional<UtilityChoice> select(const Blackboard& blackboard,
                                                      std::string_view current_action = {}) const;

private:
    std::vector<UtilityAction> actions_;
};

struct StateTransition {
    std::string target_state;
    std::function<bool(const Blackboard&)> condition;
    int priority = 0;
};

struct StateNode {
    std::string name;
    std::string parent;
    std::function<void(Blackboard&)> on_enter;
    std::function<void(Blackboard&, float)> on_tick;
    std::function<void(Blackboard&)> on_exit;
    std::vector<StateTransition> transitions;
};

class StateTree {
public:
    bool add_state(StateNode node);
    bool set_initial_state(std::string_view name, Blackboard& blackboard);
    void step(Blackboard& blackboard, float dt_seconds);
    [[nodiscard]] std::string_view active_state() const noexcept { return active_state_; }

private:
    struct TransparentStringHash {
        using is_transparent = void;
        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] std::size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    std::unordered_map<std::string, StateNode, TransparentStringHash, std::equal_to<>> states_;
    std::string active_state_;
};

enum class StimulusKind : std::uint8_t { Sight, Hearing, Damage };

struct PerceptionAgent {
    std::uint32_t id = 0U;
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 forward{0.0F, 0.0F, -1.0F};
    float sight_range = 25.0F;
    float sight_half_fov_rad = 1.04719755F;
    float hearing_range = 18.0F;
    float memory_duration_sec = 8.0F;
    std::uint32_t team = 0U;
};

struct PerceptionMemory {
    std::uint32_t target_id = 0U;
    StimulusKind kind = StimulusKind::Sight;
    Vec3 last_known_position{0.0F, 0.0F, 0.0F};
    float strength = 1.0F;
    float age_sec = 0.0F;
    bool currently_sensed = false;
};

using LineOfSightFn = std::function<bool(const Vec3&, const Vec3&)>;

class PerceptionSystem {
public:
    void upsert_agent(const PerceptionAgent& agent);
    bool remove_agent(std::uint32_t id);
    void report_sound(std::uint32_t source_id, const Vec3& position, float loudness,
                      std::uint32_t source_team = 0U);
    void report_damage(std::uint32_t victim_id, std::uint32_t attacker_id, const Vec3& attacker_pos,
                       float severity = 1.0F);
    void update(float dt_seconds, const LineOfSightFn& los_check = {});

    [[nodiscard]] std::vector<PerceptionMemory> memories_for(std::uint32_t agent_id) const;
    [[nodiscard]] std::optional<PerceptionMemory> strongest_threat(std::uint32_t agent_id) const;

private:
    std::unordered_map<std::uint32_t, PerceptionAgent> agents_;
    std::unordered_map<std::uint32_t, std::vector<PerceptionMemory>> memories_;
};

struct EqCandidate {
    Vec3 position{0.0F, 0.0F, 0.0F};
    float score = 0.0F;
    bool filtered_out = false;
};

struct EqScoreRule {
    std::string name;
    std::function<float(const Vec3&)> evaluate;
    float weight = 1.0F;
    bool require_positive = false;
};

class EnvironmentQuery {
public:
    [[nodiscard]] static std::vector<Vec3> generate_grid(const Vec3& center, float half_extent,
                                                         float step);
    [[nodiscard]] static std::vector<Vec3> generate_ring(const Vec3& center, float radius,
                                                         std::size_t sample_count);

    void add_rule(EqScoreRule rule);
    [[nodiscard]] std::vector<EqCandidate> evaluate(const std::vector<Vec3>& points) const;

private:
    std::vector<EqScoreRule> rules_;
};

}
