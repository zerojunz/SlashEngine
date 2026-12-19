#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/upscaler.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

inline constexpr std::string_view kFsr3FrameGeneration = "fsr3";
inline constexpr std::uint32_t kMaxGeneratedFrames = 3;

struct GeneratedFrames {
    NativeDevice device;
    void* commands = nullptr;
    UpscaleSize size;
    NativeTexture color;
    NativeTexture depth;
    NativeTexture motion;
    std::span<const NativeTexture> outputs;
    bool reset = false;
    Mat4 projection{};
    Mat4 camera{};
};

class FrameGenerator {
public:
    FrameGenerator() = default;
    FrameGenerator(const FrameGenerator&) = delete;
    FrameGenerator& operator=(const FrameGenerator&) = delete;
    FrameGenerator(FrameGenerator&&) = delete;
    FrameGenerator& operator=(FrameGenerator&&) = delete;
    virtual ~FrameGenerator() = default;

    [[nodiscard]] virtual Result<void> generate(const GeneratedFrames& frames) = 0;
};

struct FrameGeneratorInfo {
    std::string name;
    std::uint32_t max_frames = 1;
    // NOLINTNEXTLINE(readability-redundant-member-init): a call may leave it out
    std::function<bool(const RenderDevice& device)> supports{};
    // NOLINTNEXTLINE(readability-redundant-member-init): a call may leave it out
    std::function<std::unique_ptr<FrameGenerator>()> make{};
};

[[nodiscard]] Result<void> add_frame_generator(FrameGeneratorInfo info);
[[nodiscard]] std::optional<FrameGeneratorInfo> find_frame_generator(std::string_view name);
[[nodiscard]] std::vector<std::string> frame_generator_names();
void clear_added_frame_generators();

[[nodiscard]] bool runs_frame_generators(const RenderDevice& device);

struct FrameGeneratorChoice {
    std::string name;
    std::uint32_t frames = 1;
};
[[nodiscard]] FrameGeneratorChoice
choose_frame_generator(std::string_view name, std::uint32_t frames, const RenderDevice& device);

}
