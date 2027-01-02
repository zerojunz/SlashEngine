#pragma once

#include "slash/core/math.hpp"
#include "slash/net/binary_protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

namespace slash::net {

class SpatialInterestGrid {
public:
    explicit SpatialInterestGrid(float cell_size = 32.0F) noexcept;

    void upsert_entity(std::uint32_t entity_id, Vec3 position, bool always_relevant = false);
    void remove_entity(std::uint32_t entity_id);

    void set_peer_view(int peer_id, Vec3 position, float radius);
    void remove_peer(int peer_id);

    [[nodiscard]] std::vector<std::uint32_t> relevant_entities(int peer_id) const;

private:
    struct CellCoord {
        std::int32_t x = 0;
        std::int32_t y = 0;
        std::int32_t z = 0;
        friend bool operator==(const CellCoord&, const CellCoord&) = default;
    };
    struct CellHash {
        std::size_t operator()(const CellCoord& c) const noexcept {
            const auto hx = static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x));
            const auto hy = static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.y));
            const auto hz = static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.z));
            return static_cast<std::size_t>(hx * 73856093ULL ^ hy * 19349663ULL ^ hz * 83492791ULL);
        }
    };
    struct EntityInfo {
        Vec3 position{0.0F, 0.0F, 0.0F};
        CellCoord cell{};
        bool always_relevant = false;
    };
    struct PeerView {
        Vec3 position{0.0F, 0.0F, 0.0F};
        float radius = 64.0F;
    };

    [[nodiscard]] CellCoord cell_for(Vec3 position) const noexcept;

    float cell_size_ = 32.0F;
    std::unordered_map<std::uint32_t, EntityInfo> entities_;
    std::unordered_map<CellCoord, std::vector<std::uint32_t>, CellHash> cells_;
    std::set<std::uint32_t> always_relevant_;
    std::unordered_map<int, PeerView> peers_;
};

class BandwidthBudgeter {
public:
    void set_peer_budget(int peer_id, std::size_t bytes_per_tick);
    void mark_dirty(int peer_id, std::uint32_t entity_id, float base_priority,
                    std::size_t estimated_bytes);
    void remove_peer(int peer_id);

    [[nodiscard]] std::vector<std::uint32_t> select_for_tick(int peer_id);

private:
    struct Entry {
        float base_priority = 1.0F;
        float accumulated_priority = 0.0F;
        std::size_t estimated_bytes = 32U;
        bool dirty = false;
    };
    struct PeerState {
        std::size_t budget_bytes = 1200U;
        std::map<std::uint32_t, Entry> entries;
    };
    std::unordered_map<int, PeerState> peers_;
};

struct TimestampedSnapshot {
    double time_sec = 0.0;
    std::map<std::uint32_t, NetEntityState> entities;
};

class LagCompensationHistory {
public:
    explicit LagCompensationHistory(std::size_t max_frames = 128U) noexcept;

    void record(double time_sec, const std::map<std::uint32_t, NetEntityState>& entities);
    [[nodiscard]] std::map<std::uint32_t, NetEntityState> sample_at(double target_time_sec) const;
    [[nodiscard]] std::size_t frame_count() const noexcept { return frames_.size(); }

private:
    std::size_t max_frames_ = 128U;
    std::deque<TimestampedSnapshot> frames_;
};

class EntityInterpolator {
public:
    explicit EntityInterpolator(double interpolation_delay_sec = 0.1,
                                double max_extrapolation_sec = 0.05) noexcept;

    void push_snapshot(double time_sec, const std::map<std::uint32_t, NetEntityState>& entities);
    [[nodiscard]] std::map<std::uint32_t, NetEntityState> sample(double render_time_sec) const;
    [[nodiscard]] std::size_t buffered_snapshots() const noexcept { return frames_.size(); }

private:
    double delay_sec_ = 0.1;
    double max_extrapolation_sec_ = 0.05;
    std::deque<TimestampedSnapshot> frames_;
};

struct PredictedInput {
    std::uint32_t sequence = 0U;
    float dt = 1.0F / 60.0F;
    Vec3 move{0.0F, 0.0F, 0.0F};
    std::uint32_t buttons = 0U;
};

struct ReconciliationResult {
    NetEntityState state;
    float correction_distance = 0.0F;
    std::size_t replayed_inputs = 0U;
};

class ClientPredictor {
public:
    using StepFn = std::function<NetEntityState(const NetEntityState&, const PredictedInput&)>;

    explicit ClientPredictor(std::size_t max_unacked = 128U) noexcept;

    NetEntityState push_and_predict(const PredictedInput& input, const StepFn& step);
    ReconciliationResult reconcile(std::uint32_t ack_sequence,
                                   const NetEntityState& authoritative_state, const StepFn& step);

    void reset(const NetEntityState& initial_state);
    [[nodiscard]] const NetEntityState& current_state() const noexcept { return state_; }
    [[nodiscard]] std::size_t pending_count() const noexcept { return unacked_.size(); }

private:
    std::size_t max_unacked_ = 128U;
    NetEntityState state_;
    std::deque<PredictedInput> unacked_;
};

}
