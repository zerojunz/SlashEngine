#include "slash/net/replication.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace slash::net {
namespace {

Vec3 lerp_vec3(Vec3 a, Vec3 b, float t) noexcept {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

std::array<float, 4> nlerp_quat(const std::array<float, 4>& a, const std::array<float, 4>& b,
                                float t) noexcept {
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float sign = dot < 0.0F ? -1.0F : 1.0F;
    std::array<float, 4> out{
        a[0] + (sign * b[0] - a[0]) * t,
        a[1] + (sign * b[1] - a[1]) * t,
        a[2] + (sign * b[2] - a[2]) * t,
        a[3] + (sign * b[3] - a[3]) * t,
    };
    const float len2 = out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3];
    if (len2 > 1e-12F) {
        const float inv = 1.0F / std::sqrt(len2);
        for (float& c : out) {
            c *= inv;
        }
    } else {
        out = {0.0F, 0.0F, 0.0F, 1.0F};
    }
    return out;
}

NetEntityState interpolate_entity(const NetEntityState& a, const NetEntityState& b, float t) {
    NetEntityState out = b;
    out.position = lerp_vec3(a.position, b.position, t);
    out.rotation = nlerp_quat(a.rotation, b.rotation, t);
    out.scale = lerp_vec3(a.scale, b.scale, t);
    out.velocity = lerp_vec3(a.velocity, b.velocity, t);
    out.flags = t < 0.5F ? a.flags : b.flags;
    out.scalars.clear();
    for (const auto& [k, vb] : b.scalars) {
        const auto it = a.scalars.find(k);
        out.scalars[k] = it != a.scalars.end() ? (it->second + (vb - it->second) * t) : vb;
    }
    return out;
}

std::map<std::uint32_t, NetEntityState>
interpolate_frames(const TimestampedSnapshot& a, const TimestampedSnapshot& b, double target_time) {
    const double span = b.time_sec - a.time_sec;
    const float t =
        span > 1e-9 ? static_cast<float>(std::clamp((target_time - a.time_sec) / span, 0.0, 1.0))
                    : 1.0F;
    std::map<std::uint32_t, NetEntityState> out;
    for (const auto& [id, sb] : b.entities) {
        const auto it = a.entities.find(id);
        if (it != a.entities.end()) {
            out.emplace(id, interpolate_entity(it->second, sb, t));
        } else {
            out.emplace(id, sb);
        }
    }
    return out;
}

}

SpatialInterestGrid::SpatialInterestGrid(float cell_size) noexcept
    : cell_size_(cell_size > 1e-3F ? cell_size : 32.0F) {}

SpatialInterestGrid::CellCoord SpatialInterestGrid::cell_for(Vec3 position) const noexcept {
    return {
        static_cast<std::int32_t>(std::floor(position.x / cell_size_)),
        static_cast<std::int32_t>(std::floor(position.y / cell_size_)),
        static_cast<std::int32_t>(std::floor(position.z / cell_size_)),
    };
}

void SpatialInterestGrid::upsert_entity(std::uint32_t entity_id, Vec3 position,
                                        bool always_relevant) {
    const CellCoord next_cell = cell_for(position);
    auto it = entities_.find(entity_id);
    if (it != entities_.end()) {
        if (it->second.cell != next_cell) {
            auto cit = cells_.find(it->second.cell);
            if (cit != cells_.end()) {
                std::erase(cit->second, entity_id);
                if (cit->second.empty()) {
                    cells_.erase(cit);
                }
            }
            cells_[next_cell].push_back(entity_id);
            it->second.cell = next_cell;
        }
        it->second.position = position;
        it->second.always_relevant = always_relevant;
    } else {
        entities_.emplace(entity_id, EntityInfo{position, next_cell, always_relevant});
        cells_[next_cell].push_back(entity_id);
    }
    if (always_relevant) {
        always_relevant_.insert(entity_id);
    } else {
        always_relevant_.erase(entity_id);
    }
}

void SpatialInterestGrid::remove_entity(std::uint32_t entity_id) {
    auto it = entities_.find(entity_id);
    if (it == entities_.end()) {
        return;
    }
    auto cit = cells_.find(it->second.cell);
    if (cit != cells_.end()) {
        std::erase(cit->second, entity_id);
        if (cit->second.empty()) {
            cells_.erase(cit);
        }
    }
    always_relevant_.erase(entity_id);
    entities_.erase(it);
}

void SpatialInterestGrid::set_peer_view(int peer_id, Vec3 position, float radius) {
    peers_[peer_id] = PeerView{position, std::max(radius, 0.0F)};
}

void SpatialInterestGrid::remove_peer(int peer_id) {
    peers_.erase(peer_id);
}

std::vector<std::uint32_t> SpatialInterestGrid::relevant_entities(int peer_id) const {
    const auto pit = peers_.find(peer_id);
    if (pit == peers_.end()) {
        return {};
    }
    const PeerView& view = pit->second;
    const float r2 = view.radius * view.radius;
    std::set<std::uint32_t> unique(always_relevant_.begin(), always_relevant_.end());

    const CellCoord lo = cell_for({view.position.x - view.radius, view.position.y - view.radius,
                                   view.position.z - view.radius});
    const CellCoord hi = cell_for({view.position.x + view.radius, view.position.y + view.radius,
                                   view.position.z + view.radius});
    for (std::int32_t z = lo.z; z <= hi.z; ++z) {
        for (std::int32_t y = lo.y; y <= hi.y; ++y) {
            for (std::int32_t x = lo.x; x <= hi.x; ++x) {
                const auto cit = cells_.find({x, y, z});
                if (cit == cells_.end()) {
                    continue;
                }
                for (const std::uint32_t eid : cit->second) {
                    const auto eit = entities_.find(eid);
                    if (eit == entities_.end()) {
                        continue;
                    }
                    const float dx = eit->second.position.x - view.position.x;
                    const float dy = eit->second.position.y - view.position.y;
                    const float dz = eit->second.position.z - view.position.z;
                    if (dx * dx + dy * dy + dz * dz <= r2) {
                        unique.insert(eid);
                    }
                }
            }
        }
    }
    return {unique.begin(), unique.end()};
}

void BandwidthBudgeter::set_peer_budget(int peer_id, std::size_t bytes_per_tick) {
    peers_[peer_id].budget_bytes = bytes_per_tick;
}

void BandwidthBudgeter::mark_dirty(int peer_id, std::uint32_t entity_id, float base_priority,
                                   std::size_t estimated_bytes) {
    Entry& entry = peers_[peer_id].entries[entity_id];
    entry.base_priority = std::max(base_priority, 0.01F);
    entry.estimated_bytes = std::max<std::size_t>(estimated_bytes, 1U);
    entry.dirty = true;
}

void BandwidthBudgeter::remove_peer(int peer_id) {
    peers_.erase(peer_id);
}

std::vector<std::uint32_t> BandwidthBudgeter::select_for_tick(int peer_id) {
    const auto pit = peers_.find(peer_id);
    if (pit == peers_.end()) {
        return {};
    }
    PeerState& state = pit->second;
    std::vector<std::pair<std::uint32_t, float>> candidates;
    for (auto& [eid, entry] : state.entries) {
        if (!entry.dirty) {
            continue;
        }
        entry.accumulated_priority += entry.base_priority;
        candidates.emplace_back(eid, entry.accumulated_priority);
    }
    std::ranges::sort(candidates, [](const auto& a, const auto& b) {
        if (a.second != b.second) {
            return a.second > b.second;
        }
        return a.first < b.first;
    });

    std::vector<std::uint32_t> chosen;
    std::size_t used = 0U;
    for (const auto& [eid, prio] : candidates) {
        (void)prio;
        Entry& entry = state.entries[eid];
        if (used + entry.estimated_bytes <= state.budget_bytes || chosen.empty()) {
            if (used + entry.estimated_bytes <= state.budget_bytes) {
                used += entry.estimated_bytes;
                chosen.push_back(eid);
                entry.dirty = false;
                entry.accumulated_priority = 0.0F;
            }
        }
    }
    return chosen;
}

LagCompensationHistory::LagCompensationHistory(std::size_t max_frames) noexcept
    : max_frames_(std::max<std::size_t>(max_frames, 2U)) {}

void LagCompensationHistory::record(double time_sec,
                                    const std::map<std::uint32_t, NetEntityState>& entities) {
    if (!frames_.empty() && time_sec < frames_.back().time_sec) {
        return;
    }
    frames_.push_back({time_sec, entities});
    while (frames_.size() > max_frames_) {
        frames_.pop_front();
    }
}

std::map<std::uint32_t, NetEntityState>
LagCompensationHistory::sample_at(double target_time_sec) const {
    if (frames_.empty()) {
        return {};
    }
    if (target_time_sec <= frames_.front().time_sec) {
        return frames_.front().entities;
    }
    if (target_time_sec >= frames_.back().time_sec) {
        return frames_.back().entities;
    }
    for (std::size_t i = 1U; i < frames_.size(); ++i) {
        if (frames_[i].time_sec >= target_time_sec) {
            return interpolate_frames(frames_[i - 1U], frames_[i], target_time_sec);
        }
    }
    return frames_.back().entities;
}

EntityInterpolator::EntityInterpolator(double interpolation_delay_sec,
                                       double max_extrapolation_sec) noexcept
    : delay_sec_(std::max(interpolation_delay_sec, 0.0)),
      max_extrapolation_sec_(std::max(max_extrapolation_sec, 0.0)) {}

void EntityInterpolator::push_snapshot(double time_sec,
                                       const std::map<std::uint32_t, NetEntityState>& entities) {
    if (!frames_.empty() && time_sec <= frames_.back().time_sec) {
        return;
    }
    frames_.push_back({time_sec, entities});
    while (frames_.size() > 64U) {
        frames_.pop_front();
    }
}

std::map<std::uint32_t, NetEntityState> EntityInterpolator::sample(double render_time_sec) const {
    if (frames_.empty()) {
        return {};
    }
    const double eval_time = render_time_sec - delay_sec_;
    if (eval_time <= frames_.front().time_sec) {
        return frames_.front().entities;
    }
    if (eval_time <= frames_.back().time_sec) {
        for (std::size_t i = 1U; i < frames_.size(); ++i) {
            if (frames_[i].time_sec >= eval_time) {
                return interpolate_frames(frames_[i - 1U], frames_[i], eval_time);
            }
        }
        return frames_.back().entities;
    }
    const double extra = std::min(eval_time - frames_.back().time_sec, max_extrapolation_sec_);
    std::map<std::uint32_t, NetEntityState> out = frames_.back().entities;
    if (extra > 0.0) {
        const auto dt = static_cast<float>(extra);
        for (auto& [id, st] : out) {
            (void)id;
            st.position.x += st.velocity.x * dt;
            st.position.y += st.velocity.y * dt;
            st.position.z += st.velocity.z * dt;
        }
    }
    return out;
}

ClientPredictor::ClientPredictor(std::size_t max_unacked) noexcept
    : max_unacked_(std::max<std::size_t>(max_unacked, 1U)) {}

NetEntityState ClientPredictor::push_and_predict(const PredictedInput& input, const StepFn& step) {
    unacked_.push_back(input);
    while (unacked_.size() > max_unacked_) {
        unacked_.pop_front();
    }
    state_ = step(state_, input);
    return state_;
}

ReconciliationResult ClientPredictor::reconcile(std::uint32_t ack_sequence,
                                                const NetEntityState& authoritative_state,
                                                const StepFn& step) {
    const Vec3 before_pos = state_.position;
    while (!unacked_.empty() && unacked_.front().sequence <= ack_sequence) {
        unacked_.pop_front();
    }
    NetEntityState replayed = authoritative_state;
    for (const PredictedInput& input : unacked_) {
        replayed = step(replayed, input);
    }
    const float dx = replayed.position.x - before_pos.x;
    const float dy = replayed.position.y - before_pos.y;
    const float dz = replayed.position.z - before_pos.z;
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    state_ = replayed;
    return {replayed, dist, unacked_.size()};
}

void ClientPredictor::reset(const NetEntityState& initial_state) {
    state_ = initial_state;
    unacked_.clear();
}

}
