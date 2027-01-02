#pragma once

#include "slash/animation/animation.hpp"
#include "slash/core/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace slash::animation {

struct BonePose {
    Vec3 position{0.0F, 0.0F, 0.0F};
    std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};
    Vec3 scale{1.0F, 1.0F, 1.0F};
};

struct CompressedVec3Track {
    bool is_constant = true;
    Vec3 constant_value{0.0F, 0.0F, 0.0F};
    Vec3 bounds_min{0.0F, 0.0F, 0.0F};
    Vec3 bounds_max{0.0F, 0.0F, 0.0F};
    std::vector<float> times;
    std::vector<std::array<std::uint16_t, 3>> quantized;

    [[nodiscard]] Vec3 sample(double time) const noexcept;
    [[nodiscard]] std::size_t memory_bytes() const noexcept;
};

struct CompressedQuatSample {
    std::uint8_t largest_index = 3U;
    std::array<std::uint16_t, 3> comps{32768U, 32768U, 32768U};
};

struct CompressedQuatTrack {
    bool is_constant = true;
    std::array<float, 4> constant_value{0.0F, 0.0F, 0.0F, 1.0F};
    std::vector<float> times;
    std::vector<CompressedQuatSample> quantized;

    [[nodiscard]] std::array<float, 4> sample(double time) const noexcept;
    [[nodiscard]] std::size_t memory_bytes() const noexcept;
};

struct CompressedBoneTrack {
    std::string bone_name;
    std::uint32_t bone_index = 0U;
    CompressedVec3Track position;
    CompressedQuatTrack rotation;
    CompressedVec3Track scale{.is_constant = true,
                              .constant_value = {1.0F, 1.0F, 1.0F},
                              .bounds_min = {0.0F, 0.0F, 0.0F},
                              .bounds_max = {0.0F, 0.0F, 0.0F},
                              .times = {},
                              .quantized = {}};

    [[nodiscard]] BonePose sample(double time) const noexcept;
    [[nodiscard]] std::size_t memory_bytes() const noexcept;
};

enum class TypedValueKind : std::uint8_t {
    Float,
    Vec3,
    Quat,
    Bool,
};

struct TypedValueTrack {
    std::string path;
    TypedValueKind kind = TypedValueKind::Float;
    bool is_constant = true;
    std::vector<float> times;
    std::vector<float> float_values;
    std::vector<Vec3> vec3_values;
    std::vector<std::array<float, 4>> quat_values;
    std::vector<std::uint8_t> bool_values;

    [[nodiscard]] float sample_float(double time) const noexcept;
    [[nodiscard]] Vec3 sample_vec3(double time) const noexcept;
    [[nodiscard]] std::array<float, 4> sample_quat(double time) const noexcept;
    [[nodiscard]] bool sample_bool(double time) const noexcept;
    [[nodiscard]] std::size_t memory_bytes() const noexcept;
};

struct CompressedClip {
    std::string name;
    double duration = 1.0;
    LoopMode loop = LoopMode::None;
    std::vector<CompressedBoneTrack> bones;
    std::vector<TypedValueTrack> value_tracks;
    std::size_t uncompressed_bytes = 0U;

    [[nodiscard]] double wrap_time(double time) const noexcept;
    void evaluate_pose(double time, std::vector<BonePose>& out_pose) const;
    [[nodiscard]] std::size_t memory_bytes() const noexcept;
    [[nodiscard]] float compression_ratio() const noexcept;
};

struct CompressionSettings {
    float position_tolerance = 1e-4F;
    float rotation_tolerance = 1e-4F;
    float scale_tolerance = 1e-4F;
    float scalar_tolerance = 1e-4F;
};

[[nodiscard]] CompressedVec3Track compress_vec3_track(const std::vector<float>& times,
                                                      const std::vector<Vec3>& values,
                                                      float tolerance = 1e-4F);

[[nodiscard]] CompressedQuatTrack
compress_quat_track(const std::vector<float>& times,
                    const std::vector<std::array<float, 4>>& values, float tolerance = 1e-4F);

[[nodiscard]] CompressedClip compress_animation(const Animation& animation, std::string_view name,
                                                const CompressionSettings& settings = {});

}
