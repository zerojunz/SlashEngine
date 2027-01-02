#include "slash/npc/behavior_tree.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace slash::npc {
namespace {

constexpr float kEpsilon = 1.0e-5F;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTwoPi = 2.0F * kPi;

[[nodiscard]] float finite_or(float v, float fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

[[nodiscard]] float dist_3d(Vec3 a, Vec3 b) noexcept {
    const double dx = static_cast<double>(a.x) - static_cast<double>(b.x);
    const double dy = static_cast<double>(a.y) - static_cast<double>(b.y);
    const double dz = static_cast<double>(a.z) - static_cast<double>(b.z);
    return static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
}

[[nodiscard]] Vec3 normalize_safe(Vec3 v, Vec3 fallback) noexcept {
    const auto vx = static_cast<double>(v.x);
    const auto vy = static_cast<double>(v.y);
    const auto vz = static_cast<double>(v.z);
    const double len2 = vx * vx + vy * vy + vz * vz;
    if (!std::isfinite(len2) ||
        len2 <= static_cast<double>(kEpsilon) * static_cast<double>(kEpsilon)) {
        return fallback;
    }
    const double inv = 1.0 / std::sqrt(len2);
    return {static_cast<real_t>(vx * inv), static_cast<real_t>(vy * inv),
            static_cast<real_t>(vz * inv)};
}

}

void Blackboard::set(std::string key, BlackboardValue value) {
    entries_[std::move(key)] = std::move(value);
}

bool Blackboard::erase(std::string_view key) {
    const auto it = entries_.find(key);
    if (it == entries_.end()) {
        return false;
    }
    entries_.erase(it);
    return true;
}

void Blackboard::clear() noexcept {
    entries_.clear();
}

bool Blackboard::has(std::string_view key) const noexcept {
    return entries_.find(key) != entries_.end();
}

const BlackboardValue* Blackboard::find(std::string_view key) const noexcept {
    const auto it = entries_.find(key);
    return it != entries_.end() ? &it->second : nullptr;
}

bool Blackboard::get_bool(std::string_view key, bool fallback) const noexcept {
    const BlackboardValue* v = find(key);
    if (v != nullptr && std::holds_alternative<bool>(*v)) {
        return std::get<bool>(*v);
    }
    return fallback;
}

std::int64_t Blackboard::get_int(std::string_view key, std::int64_t fallback) const noexcept {
    const BlackboardValue* v = find(key);
    if (v != nullptr && std::holds_alternative<std::int64_t>(*v)) {
        return std::get<std::int64_t>(*v);
    }
    return fallback;
}

float Blackboard::get_float(std::string_view key, float fallback) const noexcept {
    const BlackboardValue* v = find(key);
    if (v != nullptr && std::holds_alternative<float>(*v)) {
        return std::get<float>(*v);
    }
    return fallback;
}

std::string Blackboard::get_string(std::string_view key, std::string_view fallback) const {
    const BlackboardValue* v = find(key);
    if (v != nullptr && std::holds_alternative<std::string>(*v)) {
        return std::get<std::string>(*v);
    }
    return std::string(fallback);
}

Vec3 Blackboard::get_vec3(std::string_view key, Vec3 fallback) const noexcept {
    const BlackboardValue* v = find(key);
    if (v != nullptr && std::holds_alternative<Vec3>(*v)) {
        return std::get<Vec3>(*v);
    }
    return fallback;
}

BtActionNode::BtActionNode(BtActionFn fn) : fn_(std::move(fn)) {}

BtStatus BtActionNode::tick(BtContext& ctx) {
    return fn_ ? fn_(ctx) : BtStatus::Failure;
}

BtConditionNode::BtConditionNode(BtConditionFn fn) : fn_(std::move(fn)) {}

BtStatus BtConditionNode::tick(BtContext& ctx) {
    return (fn_ && fn_(ctx)) ? BtStatus::Success : BtStatus::Failure;
}

BtSequenceNode::BtSequenceNode(std::vector<std::unique_ptr<BtNode>> children) {
    children_.reserve(children.size());
    for (auto& child : children) {
        if (child != nullptr) {
            children_.push_back(std::move(child));
        }
    }
}

void BtSequenceNode::add_child(std::unique_ptr<BtNode> child) {
    if (child != nullptr) {
        children_.push_back(std::move(child));
    }
}

BtStatus BtSequenceNode::tick(BtContext& ctx) {
    while (running_index_ < children_.size()) {
        const BtStatus st = children_[running_index_]->tick(ctx);
        if (st == BtStatus::Running) {
            return BtStatus::Running;
        }
        if (st == BtStatus::Failure) {
            running_index_ = 0U;
            return BtStatus::Failure;
        }
        ++running_index_;
    }
    running_index_ = 0U;
    return BtStatus::Success;
}

void BtSequenceNode::reset() noexcept {
    running_index_ = 0U;
    for (const auto& child : children_) {
        child->reset();
    }
}

BtSelectorNode::BtSelectorNode(std::vector<std::unique_ptr<BtNode>> children) {
    children_.reserve(children.size());
    for (auto& child : children) {
        if (child != nullptr) {
            children_.push_back(std::move(child));
        }
    }
}

void BtSelectorNode::add_child(std::unique_ptr<BtNode> child) {
    if (child != nullptr) {
        children_.push_back(std::move(child));
    }
}

BtStatus BtSelectorNode::tick(BtContext& ctx) {
    while (running_index_ < children_.size()) {
        const BtStatus st = children_[running_index_]->tick(ctx);
        if (st == BtStatus::Running) {
            return BtStatus::Running;
        }
        if (st == BtStatus::Success) {
            running_index_ = 0U;
            return BtStatus::Success;
        }
        ++running_index_;
    }
    running_index_ = 0U;
    return BtStatus::Failure;
}

void BtSelectorNode::reset() noexcept {
    running_index_ = 0U;
    for (const auto& child : children_) {
        child->reset();
    }
}

BtParallelNode::BtParallelNode(ParallelPolicy success_policy, ParallelPolicy failure_policy,
                               std::vector<std::unique_ptr<BtNode>> children)
    : success_policy_(success_policy), failure_policy_(failure_policy) {
    children_.reserve(children.size());
    for (auto& child : children) {
        if (child != nullptr) {
            children_.push_back(std::move(child));
        }
    }
}

void BtParallelNode::add_child(std::unique_ptr<BtNode> child) {
    if (child != nullptr) {
        children_.push_back(std::move(child));
    }
}

BtStatus BtParallelNode::tick(BtContext& ctx) {
    if (children_.empty()) {
        return BtStatus::Success;
    }
    std::size_t successes = 0U;
    std::size_t failures = 0U;
    for (const auto& child : children_) {
        const BtStatus st = child->tick(ctx);
        if (st == BtStatus::Success) {
            ++successes;
        } else if (st == BtStatus::Failure) {
            ++failures;
        }
    }
    if ((failure_policy_ == ParallelPolicy::RequireOne && failures > 0U) ||
        (failure_policy_ == ParallelPolicy::RequireAll && failures == children_.size())) {
        reset();
        return BtStatus::Failure;
    }
    if ((success_policy_ == ParallelPolicy::RequireOne && successes > 0U) ||
        (success_policy_ == ParallelPolicy::RequireAll && successes == children_.size())) {
        reset();
        return BtStatus::Success;
    }
    return BtStatus::Running;
}

void BtParallelNode::reset() noexcept {
    for (const auto& child : children_) {
        child->reset();
    }
}

BtInverterNode::BtInverterNode(std::unique_ptr<BtNode> child) : child_(std::move(child)) {}

BtStatus BtInverterNode::tick(BtContext& ctx) {
    if (child_ == nullptr) {
        return BtStatus::Failure;
    }
    const BtStatus st = child_->tick(ctx);
    if (st == BtStatus::Success) {
        return BtStatus::Failure;
    }
    if (st == BtStatus::Failure) {
        return BtStatus::Success;
    }
    return BtStatus::Running;
}

void BtInverterNode::reset() noexcept {
    if (child_ != nullptr) {
        child_->reset();
    }
}

BtCooldownNode::BtCooldownNode(float cooldown_seconds, std::unique_ptr<BtNode> child)
    : cooldown_seconds_(
          (std::isfinite(cooldown_seconds) && cooldown_seconds > 0.0F) ? cooldown_seconds : 0.0F),
      child_(std::move(child)) {}

BtStatus BtCooldownNode::tick(BtContext& ctx) {
    const float dt = (std::isfinite(ctx.dt) && ctx.dt > 0.0F) ? ctx.dt : 0.0F;
    if (remaining_seconds_ > 0.0F) {
        remaining_seconds_ = std::max(0.0F, remaining_seconds_ - dt);
        if (remaining_seconds_ > 0.0F) {
            return BtStatus::Failure;
        }
    }
    if (child_ == nullptr) {
        return BtStatus::Failure;
    }
    const BtStatus st = child_->tick(ctx);
    if (st == BtStatus::Success) {
        remaining_seconds_ = cooldown_seconds_;
    }
    return st;
}

void BtCooldownNode::reset() noexcept {
    remaining_seconds_ = 0.0F;
    if (child_ != nullptr) {
        child_->reset();
    }
}

BehaviorTree::BehaviorTree(std::unique_ptr<BtNode> root) : root_(std::move(root)) {}

void BehaviorTree::set_root(std::unique_ptr<BtNode> root) {
    root_ = std::move(root);
    tick_count_ = 0U;
}

BtStatus BehaviorTree::tick(Blackboard& blackboard, float dt_seconds) {
    if (root_ == nullptr) {
        return BtStatus::Failure;
    }
    ++tick_count_;
    BtContext ctx{.blackboard = &blackboard, .dt = dt_seconds, .tick = tick_count_};
    return root_->tick(ctx);
}

void BehaviorTree::reset() noexcept {
    tick_count_ = 0U;
    if (root_ != nullptr) {
        root_->reset();
    }
}

void UtilitySelector::add_action(UtilityAction action) {
    actions_.push_back(std::move(action));
}

std::optional<UtilityChoice> UtilitySelector::select(const Blackboard& blackboard,
                                                     std::string_view current_action) const {
    if (actions_.empty()) {
        return std::nullopt;
    }
    std::optional<UtilityChoice> best;
    for (const UtilityAction& action : actions_) {
        if (action.considerations.empty()) {
            continue;
        }
        double weighted_sum = 0.0;
        double weight_sum = 0.0;
        double product = 1.0;
        std::size_t active_count = 0U;
        for (const UtilityConsideration& c : action.considerations) {
            if (!c.score_fn || !std::isfinite(c.weight) || c.weight <= 0.0F) {
                continue;
            }
            const float raw = c.score_fn(blackboard);
            const double clamped =
                std::isfinite(raw) ? static_cast<double>(std::clamp(raw, 0.0F, 1.0F)) : 0.0;
            const auto w = static_cast<double>(c.weight);
            weighted_sum += clamped * w;
            weight_sum += w;
            product *= clamped;
            ++active_count;
        }
        if (active_count == 0U || weight_sum <= 0.0) {
            continue;
        }
        const double mod = 1.0 - (1.0 / static_cast<double>(active_count));
        const double compensated = product + ((1.0 - product) * mod * product);
        const double mean_weighted = weighted_sum / weight_sum;
        double final_score_d = 0.5 * (compensated + mean_weighted);
        const bool is_current = !current_action.empty() && action.name == current_action;
        if (is_current && std::isfinite(action.inertia_bonus)) {
            final_score_d += static_cast<double>(action.inertia_bonus);
        }
        if (!std::isfinite(final_score_d)) {
            continue;
        }
        const auto final_score = static_cast<float>(final_score_d);
        if (!best.has_value() || final_score > best->score ||
            (final_score == best->score && is_current)) {
            best = UtilityChoice{.action_name = action.name, .score = final_score};
        }
    }
    return best;
}

bool StateTree::add_state(StateNode node) {
    if (node.name.empty() || states_.contains(node.name)) {
        return false;
    }
    std::stable_sort(
        node.transitions.begin(), node.transitions.end(),
        [](const StateTransition& a, const StateTransition& b) { return a.priority > b.priority; });
    const std::string key = node.name;
    states_.emplace(key, std::move(node));
    return true;
}

bool StateTree::set_initial_state(std::string_view name, Blackboard& blackboard) {
    const auto it = states_.find(name);
    if (it == states_.end()) {
        return false;
    }
    active_state_ = it->first;
    if (it->second.on_enter) {
        it->second.on_enter(blackboard);
    }
    return true;
}

void StateTree::step(Blackboard& blackboard, float dt_seconds) {
    const auto it = states_.find(active_state_);
    if (it == states_.end()) {
        return;
    }
    const StateNode* cur = &it->second;
    if (cur->on_tick) {
        cur->on_tick(blackboard, dt_seconds);
    }

    auto check_transitions = [&](const StateNode& node) -> std::string {
        for (const StateTransition& tr : node.transitions) {
            if (tr.condition && tr.condition(blackboard) && states_.contains(tr.target_state)) {
                return tr.target_state;
            }
        }
        return {};
    };

    std::string next = check_transitions(*cur);
    if (next.empty() && !cur->parent.empty()) {
        const auto pit = states_.find(cur->parent);
        if (pit != states_.end()) {
            next = check_transitions(pit->second);
        }
    }

    if (!next.empty() && next != active_state_) {
        if (cur->on_exit) {
            cur->on_exit(blackboard);
        }
        active_state_ = next;
        const auto nit = states_.find(active_state_);
        if (nit != states_.end() && nit->second.on_enter) {
            nit->second.on_enter(blackboard);
        }
    }
}

void PerceptionSystem::upsert_agent(const PerceptionAgent& agent) {
    if (agent.id == 0U) {
        return;
    }
    agents_[agent.id] = agent;
}

bool PerceptionSystem::remove_agent(std::uint32_t id) {
    memories_.erase(id);
    return agents_.erase(id) > 0U;
}

void PerceptionSystem::report_sound(std::uint32_t source_id, const Vec3& position, float loudness,
                                    std::uint32_t source_team) {
    const float loud = (std::isfinite(loudness) && loudness > 0.0F) ? loudness : 0.0F;
    if (loud <= 0.0F) {
        return;
    }
    for (const auto& [aid, agent] : agents_) {
        if (aid == source_id || (source_team != 0U && agent.team == source_team)) {
            continue;
        }
        const float d = dist_3d(agent.position, position);
        const float hearing = std::max(0.0F, finite_or(agent.hearing_range, 0.0F));
        const float effective_range = hearing * loud;
        if (!std::isfinite(d) || !std::isfinite(effective_range) || d > effective_range ||
            effective_range <= kEpsilon) {
            continue;
        }
        const float strength = std::clamp(1.0F - (d / effective_range), 0.1F, 1.0F);
        std::vector<PerceptionMemory>& list = memories_[aid];
        const auto mit = std::find_if(list.begin(), list.end(), [&](const PerceptionMemory& m) {
            return m.target_id == source_id && m.kind == StimulusKind::Hearing;
        });
        if (mit != list.end()) {
            mit->last_known_position = position;
            mit->strength = std::max(mit->strength, strength);
            mit->age_sec = 0.0F;
            mit->currently_sensed = true;
        } else {
            list.push_back({.target_id = source_id,
                            .kind = StimulusKind::Hearing,
                            .last_known_position = position,
                            .strength = strength,
                            .age_sec = 0.0F,
                            .currently_sensed = true});
        }
    }
}

void PerceptionSystem::report_damage(std::uint32_t victim_id, std::uint32_t attacker_id,
                                     const Vec3& attacker_pos, float severity) {
    if (!agents_.contains(victim_id) || victim_id == attacker_id) {
        return;
    }
    const float sev =
        (std::isfinite(severity) && severity > 0.0F) ? std::clamp(severity, 0.1F, 2.0F) : 1.0F;
    std::vector<PerceptionMemory>& list = memories_[victim_id];
    const auto mit = std::find_if(list.begin(), list.end(), [&](const PerceptionMemory& m) {
        return m.target_id == attacker_id && m.kind == StimulusKind::Damage;
    });
    if (mit != list.end()) {
        mit->last_known_position = attacker_pos;
        mit->strength = std::max(mit->strength, sev);
        mit->age_sec = 0.0F;
        mit->currently_sensed = true;
    } else {
        list.push_back({.target_id = attacker_id,
                        .kind = StimulusKind::Damage,
                        .last_known_position = attacker_pos,
                        .strength = sev,
                        .age_sec = 0.0F,
                        .currently_sensed = true});
    }
}

void PerceptionSystem::update(float dt_seconds, const LineOfSightFn& los_check) {
    const float dt = (std::isfinite(dt_seconds) && dt_seconds > 0.0F) ? dt_seconds : 0.0F;

    for (auto& [aid, list] : memories_) {
        const auto ait = agents_.find(aid);
        const float max_age = ait != agents_.end()
                                  ? std::max(0.1F, finite_or(ait->second.memory_duration_sec, 8.0F))
                                  : 8.0F;
        for (PerceptionMemory& m : list) {
            m.currently_sensed = false;
            m.age_sec += dt;
        }
        std::erase_if(list, [max_age](const PerceptionMemory& m) { return m.age_sec > max_age; });
    }

    for (const auto& [aid, perceiver] : agents_) {
        const Vec3 fwd = normalize_safe(perceiver.forward, {0.0F, 0.0F, -1.0F});
        const float half_fov =
            std::clamp(finite_or(perceiver.sight_half_fov_rad, 1.04719755F), 0.0F, kPi);
        const Vec2f cos_sin_fov = slash::cos_sin(half_fov);
        const float cos_half_fov = cos_sin_fov.x;
        const float range = std::max(0.0F, finite_or(perceiver.sight_range, 0.0F));
        if (range <= kEpsilon) {
            continue;
        }

        for (const auto& [tid, target] : agents_) {
            if (tid == aid || (perceiver.team != 0U && perceiver.team == target.team)) {
                continue;
            }
            const float d = dist_3d(perceiver.position, target.position);
            if (!std::isfinite(d) || d > range) {
                continue;
            }
            const Vec3 to_t = normalize_safe({target.position.x - perceiver.position.x,
                                              target.position.y - perceiver.position.y,
                                              target.position.z - perceiver.position.z},
                                             fwd);
            const auto cos_angle =
                static_cast<float>(static_cast<double>(fwd.x) * static_cast<double>(to_t.x) +
                                   static_cast<double>(fwd.y) * static_cast<double>(to_t.y) +
                                   static_cast<double>(fwd.z) * static_cast<double>(to_t.z));
            if (d > kEpsilon && cos_angle < cos_half_fov) {
                continue;
            }
            if (los_check && !los_check(perceiver.position, target.position)) {
                continue;
            }

            const float strength = std::clamp(1.0F - (d / range) * 0.5F, 0.2F, 1.0F);
            std::vector<PerceptionMemory>& list = memories_[aid];
            const auto mit = std::find_if(list.begin(), list.end(), [&](const PerceptionMemory& m) {
                return m.target_id == tid && m.kind == StimulusKind::Sight;
            });
            if (mit != list.end()) {
                mit->last_known_position = target.position;
                mit->strength = strength;
                mit->age_sec = 0.0F;
                mit->currently_sensed = true;
            } else {
                list.push_back({.target_id = tid,
                                .kind = StimulusKind::Sight,
                                .last_known_position = target.position,
                                .strength = strength,
                                .age_sec = 0.0F,
                                .currently_sensed = true});
            }
        }
    }
}

std::vector<PerceptionMemory> PerceptionSystem::memories_for(std::uint32_t agent_id) const {
    const auto it = memories_.find(agent_id);
    if (it == memories_.end()) {
        return {};
    }
    return it->second;
}

std::optional<PerceptionMemory> PerceptionSystem::strongest_threat(std::uint32_t agent_id) const {
    const auto it = memories_.find(agent_id);
    if (it == memories_.end() || it->second.empty()) {
        return std::nullopt;
    }
    const auto best = std::max_element(it->second.begin(), it->second.end(),
                                       [](const PerceptionMemory& a, const PerceptionMemory& b) {
                                           const float sa = a.strength / (1.0F + a.age_sec);
                                           const float sb = b.strength / (1.0F + b.age_sec);
                                           if (sa != sb) {
                                               return sa < sb;
                                           }
                                           return a.target_id > b.target_id;
                                       });
    return *best;
}

std::vector<Vec3> EnvironmentQuery::generate_grid(const Vec3& center, float half_extent,
                                                  float step) {
    std::vector<Vec3> out;
    if (!std::isfinite(half_extent) || !std::isfinite(step) || half_extent < 0.0F ||
        step <= 1.0e-3F) {
        return out;
    }
    const float raw_steps = std::floor(half_extent / step);
    const int steps = (!std::isfinite(raw_steps) || raw_steps >= 64.0F)
                          ? 64
                          : std::max(0, static_cast<int>(raw_steps));
    const std::size_t side = static_cast<std::size_t>(steps) * 2U + 1U;
    out.reserve(side * side);
    for (int iz = -steps; iz <= steps; ++iz) {
        for (int ix = -steps; ix <= steps; ++ix) {
            out.push_back({center.x + static_cast<float>(ix) * step, center.y,
                           center.z + static_cast<float>(iz) * step});
        }
    }
    return out;
}

std::vector<Vec3> EnvironmentQuery::generate_ring(const Vec3& center, float radius,
                                                  std::size_t sample_count) {
    std::vector<Vec3> out;
    if (!std::isfinite(radius) || radius < 0.0F || sample_count == 0U) {
        return out;
    }
    const std::size_t count = std::min<std::size_t>(sample_count, 512U);
    out.reserve(count);
    for (std::size_t i = 0U; i < count; ++i) {
        const float angle = (kTwoPi * static_cast<float>(i)) / static_cast<float>(count);
        const Vec2f cs = slash::cos_sin(angle);
        out.push_back({center.x + cs.x * radius, center.y, center.z + cs.y * radius});
    }
    return out;
}

void EnvironmentQuery::add_rule(EqScoreRule rule) {
    rules_.push_back(std::move(rule));
}

std::vector<EqCandidate> EnvironmentQuery::evaluate(const std::vector<Vec3>& points) const {
    std::vector<EqCandidate> candidates;
    candidates.reserve(points.size());

    for (const Vec3& p : points) {
        EqCandidate c{.position = p, .score = 0.0F, .filtered_out = false};
        for (const EqScoreRule& rule : rules_) {
            if (!rule.evaluate) {
                continue;
            }
            const float val = rule.evaluate(p);
            if (!std::isfinite(val)) {
                c.filtered_out = true;
                break;
            }
            if (rule.require_positive && val <= 0.0F) {
                c.filtered_out = true;
                break;
            }
            const float w = std::isfinite(rule.weight) ? rule.weight : 1.0F;
            const float next = c.score + val * w;
            if (!std::isfinite(next)) {
                c.filtered_out = true;
                break;
            }
            c.score = next;
        }
        candidates.push_back(c);
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const EqCandidate& a, const EqCandidate& b) {
                         if (a.filtered_out != b.filtered_out) {
                             return !a.filtered_out;
                         }
                         return a.score > b.score;
                     });
    return candidates;
}

}
