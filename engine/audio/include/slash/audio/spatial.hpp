#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace slash::audio {

struct ListenerPose {
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 forward{0.0F, 0.0F, -1.0F};
    Vec3 up{0.0F, 1.0F, 0.0F};
    Vec3 velocity{0.0F, 0.0F, 0.0F};
};

struct HrtfConfig {
    float head_radius_m = 0.0875F;
    float speed_of_sound_mps = 343.0F;
    std::uint32_t sample_rate = 48000U;
    float min_distance = 0.25F;
    float max_distance = 100.0F;
    float rolloff_factor = 1.0F;
};

struct HrtfParameters {
    float left_gain = 1.0F;
    float right_gain = 1.0F;
    float left_delay_samples = 0.0F;
    float right_delay_samples = 0.0F;
    float left_lpf_hz = 20000.0F;
    float right_lpf_hz = 20000.0F;
    float elevation_shelf_gain = 1.0F;
    float azimuth_rad = 0.0F;
    float elevation_rad = 0.0F;
    float distance_attenuation = 1.0F;
};

[[nodiscard]] HrtfParameters compute_hrtf_parameters(const ListenerPose& listener,
                                                     const Vec3& source_position,
                                                     const HrtfConfig& config = {}) noexcept;

class HrtfSpatializer {
public:
    explicit HrtfSpatializer(const HrtfConfig& config = {});

    void reset() noexcept;
    void set_config(const HrtfConfig& config);
    [[nodiscard]] const HrtfConfig& config() const noexcept { return config_; }

    void process_mono_to_stereo(const float* mono_in, float* stereo_interleaved_out,
                                std::size_t frame_count, const ListenerPose& listener,
                                const Vec3& source_position, float extra_gain = 1.0F,
                                float extra_low_pass_hz = 20000.0F);

private:
    HrtfConfig config_;
    std::vector<float> delay_line_;
    std::size_t write_cursor_ = 0U;
    float left_lpf_state_ = 0.0F;
    float right_lpf_state_ = 0.0F;
    float prev_left_gain_ = 1.0F;
    float prev_right_gain_ = 1.0F;
    bool primed_ = false;
};

struct AcousticMaterial {
    float transmission_gain = 0.25F;
    float low_pass_hz = 1200.0F;
    float absorption = 0.5F;
};

struct AcousticOccluder {
    std::uint32_t id = 0U;
    Vec3 min_bounds{0.0F, 0.0F, 0.0F};
    Vec3 max_bounds{0.0F, 0.0F, 0.0F};
    AcousticMaterial material;
    bool active = true;
};

struct AcousticPortal {
    std::uint32_t id = 0U;
    Vec3 center{0.0F, 0.0F, 0.0F};
    Vec3 normal{0.0F, 0.0F, 1.0F};
    float half_width = 1.0F;
    float half_height = 1.5F;
    float openness = 1.0F;
    std::uint32_t room_a = 0U;
    std::uint32_t room_b = 0U;
};

struct AcousticOcclusionResult {
    float direct_gain = 1.0F;
    float low_pass_hz = 20000.0F;
    float occlusion = 0.0F;
    float obstruction = 0.0F;
    std::uint32_t hit_count = 0U;
    std::uint32_t via_portal_id = 0U;
    Vec3 effective_source_position{0.0F, 0.0F, 0.0F};
};

class AcousticScene {
public:
    void clear() noexcept;
    void upsert_occluder(const AcousticOccluder& occluder);
    bool remove_occluder(std::uint32_t id);
    void upsert_portal(const AcousticPortal& portal);
    bool remove_portal(std::uint32_t id);
    bool set_portal_openness(std::uint32_t id, float openness);

    [[nodiscard]] std::size_t occluder_count() const noexcept { return occluders_.size(); }
    [[nodiscard]] std::size_t portal_count() const noexcept { return portals_.size(); }

    [[nodiscard]] AcousticOcclusionResult query(const Vec3& listener_position,
                                                const Vec3& source_position) const noexcept;

private:
    std::vector<AcousticOccluder> occluders_;
    std::vector<AcousticPortal> portals_;
};

class PartitionedConvolver {
public:
    PartitionedConvolver() = default;

    [[nodiscard]] Result<void> load_impulse_response(const std::vector<float>& impulse_response,
                                                     std::size_t block_size = 128U);
    void reset() noexcept;

    [[nodiscard]] bool loaded() const noexcept { return !partitions_re_.empty(); }
    [[nodiscard]] std::size_t block_size() const noexcept { return block_size_; }
    [[nodiscard]] std::size_t partition_count() const noexcept { return partitions_re_.size(); }
    [[nodiscard]] std::size_t impulse_length() const noexcept { return impulse_length_; }

    void process(const float* input, float* output, std::size_t sample_count, float wet = 1.0F,
                 float dry = 0.0F);

private:
    void process_block(const float* input_block, float* wet_out);

    std::size_t block_size_ = 0U;
    std::size_t fft_size_ = 0U;
    std::size_t impulse_length_ = 0U;
    std::vector<std::vector<float>> partitions_re_;
    std::vector<std::vector<float>> partitions_im_;
    std::vector<std::vector<float>> fdl_re_;
    std::vector<std::vector<float>> fdl_im_;
    std::size_t fdl_cursor_ = 0U;
    std::vector<float> input_accum_;
    std::size_t input_fill_ = 0U;
    std::vector<float> output_queue_;
    std::size_t output_read_ = 0U;
    std::vector<float> overlap_;
    std::vector<float> accum_re_;
    std::vector<float> accum_im_;
};

enum class VoiceState : std::uint8_t { Active, Virtual, Stolen };

enum class VoiceStealPolicy : std::uint8_t { Virtualize, Kill };

struct VoiceDescriptor {
    std::uint32_t id = 0U;
    std::uint8_t priority = 128U;
    float linear_gain = 1.0F;
    float distance = 0.0F;
    float max_distance = 100.0F;
    float playback_time_sec = 0.0F;
    float duration_sec = 0.0F;
    bool looping = false;
    VoiceStealPolicy steal_policy = VoiceStealPolicy::Virtualize;
    VoiceState state = VoiceState::Active;
    float audibility_score = 0.0F;
};

struct VoicePoolStats {
    std::size_t active_count = 0U;
    std::size_t virtual_count = 0U;
    std::size_t stolen_count = 0U;
    std::size_t promoted_count = 0U;
    std::size_t demoted_count = 0U;
};

class VoicePriorityPool {
public:
    explicit VoicePriorityPool(std::size_t max_active_voices = 64U) noexcept;

    void set_max_active_voices(std::size_t max_active_voices) noexcept;
    [[nodiscard]] std::size_t max_active_voices() const noexcept { return max_active_voices_; }

    void clear() noexcept;
    bool add_voice(const VoiceDescriptor& voice);
    bool update_voice_metrics(std::uint32_t id, float linear_gain, float distance,
                              std::uint8_t priority);
    bool remove_voice(std::uint32_t id);

    [[nodiscard]] const VoiceDescriptor* find_voice(std::uint32_t id) const noexcept;
    [[nodiscard]] std::size_t voice_count() const noexcept { return voices_.size(); }

    VoicePoolStats update(float dt_seconds);

private:
    std::size_t max_active_voices_ = 64U;
    std::vector<VoiceDescriptor> voices_;
};

struct RtpcCurvePoint {
    float input = 0.0F;
    float output = 0.0F;
};

struct RtpcBinding {
    std::string parameter_name;
    std::string target_property;
    std::vector<RtpcCurvePoint> points;
};

class RtpcSystem {
public:
    void define_parameter(std::string name, float default_value, float min_value, float max_value,
                          float slew_rate_per_sec = 0.0F);
    bool set_target(std::string_view name, float value);
    bool set_immediate(std::string_view name, float value);
    [[nodiscard]] float current_value(std::string_view name, float fallback = 0.0F) const noexcept;
    [[nodiscard]] float target_value(std::string_view name, float fallback = 0.0F) const noexcept;

    void step(float dt_seconds) noexcept;

    void add_binding(RtpcBinding binding);
    [[nodiscard]] float evaluate_curve(const std::vector<RtpcCurvePoint>& points,
                                       float input) const noexcept;
    [[nodiscard]] float evaluate_property(std::string_view target_property,
                                          float fallback = 0.0F) const noexcept;

private:
    struct ParamState {
        float current = 0.0F;
        float target = 0.0F;
        float min_value = 0.0F;
        float max_value = 1.0F;
        float slew_rate = 0.0F;
    };

    struct StringHash {
        using is_transparent = void;
        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
        [[nodiscard]] std::size_t operator()(const std::string& s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    std::unordered_map<std::string, ParamState, StringHash, std::equal_to<>> params_;
    std::vector<RtpcBinding> bindings_;
};

}
