#pragma once

#include "taa.hpp"

#include "slash/render/device.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::render::detail {

using Float4 = std::array<float, 4>;

inline constexpr Mat4 kNoCamera{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};

inline constexpr std::uint32_t kOpticalFlowLevels = 7;
inline constexpr std::uint32_t kOpticalFlowBlock = 8;

[[nodiscard]] std::array<std::uint32_t, 2>
optical_flow_size(std::uint32_t width, std::uint32_t height, std::uint32_t level);

struct OpticalFlowHistory {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::array<std::vector<std::uint8_t>, kOpticalFlowLevels> luma;
    std::vector<float> scene_histograms;
    std::uint32_t scene_history = 0;
    std::uint32_t frame_index = 0;
};

struct OpticalFlow {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::int32_t> vectors;
    std::uint32_t scene_history = 0;
};

[[nodiscard]] OpticalFlow run_optical_flow(std::span<const std::uint8_t> rgba, std::uint32_t width,
                                           std::uint32_t height, bool reset,
                                           OpticalFlowHistory& history);

struct FrameGenerationCamera {
    Float4 view_depth{};
    bool ortho = false;
    float tan_half_fov = 1.0F;
};
[[nodiscard]] FrameGenerationCamera frame_generation_camera(const Mat4& projection);

struct FrameGenerationInputs {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<const float> depth;
    std::span<const float> motion;
    std::array<Float4, 4> reprojection{};
    FrameGenerationCamera camera;
};

struct FramePrepared {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> dilated_depth;
    std::vector<float> dilated_motion;
    std::vector<std::uint32_t> previous_depth;
    FrameGenerationCamera camera;
};

[[nodiscard]] FramePrepared prepare_frame_generation(const FrameGenerationInputs& inputs,
                                                     std::uint32_t display_width,
                                                     std::uint32_t display_height);

struct FrameGenerationHistory {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> previous;
    std::uint32_t frames = 0;
    OpticalFlowHistory flow;
};

void run_frame_generation(std::span<const std::uint8_t> current, std::uint32_t width,
                          std::uint32_t height, const FramePrepared& prepared, bool reset,
                          FrameGenerationHistory& history, std::span<std::uint8_t> out);


enum class FrameGenerationPass : std::uint8_t {
    ClearWords = 0,
    ClearAtoms,
    CopyWords,
    Prepare,
    Pack,
    Luma,
    Histogram,
    SceneChange,
    Search,
    Filter,
    Scale,
    Setup,
    Reconstruct,
    GamePrimary,
    GameSecondary,
    GamePyramid,
    FlowField,
    Disocclusion,
    Interpolate,
    InpaintPyramid,
    Inpaint,
};

enum class FrameGenerationSection : std::uint8_t {
    PrevRgba = 0,
    CurRgba,
    PrevLuma,
    CurLuma,
    SceneKept,
    State,
    Searched,
    Vectors,
    Prediction,
    GamePyramid,
    Disocclusion,
    OutRgba,
    Mask,
    InpaintPyramid,
    DilatedDepth,
    DilatedMotion,
    PreviousDepth,
    InterpolatedDepth,
    GameField,
    FlowField,
    Histograms,
    Count,
};

struct FrameGenerationLayout {
    std::array<std::uint32_t, 2> render{};
    std::array<std::uint32_t, 2> display{};
    std::array<std::uint32_t, static_cast<std::size_t>(FrameGenerationSection::Count)> sections{};
    std::uint32_t words = 0;
    std::uint32_t atoms = 0;
};
[[nodiscard]] FrameGenerationLayout frame_generation_layout(std::uint32_t render_width,
                                                            std::uint32_t render_height,
                                                            std::uint32_t display_width,
                                                            std::uint32_t display_height);

struct FrameGenerationUniforms {
    std::array<std::uint32_t, 4> step{};
    std::array<std::int32_t, 4> sizes{};
    std::array<std::int32_t, 4> flow_sizes{};
    Float4 view_depth{};
    Float4 camera{};
    std::array<Float4, 4> reprojection{};
    std::array<std::uint32_t, 32> sections{};
};
static_assert(sizeof(FrameGenerationUniforms) == 272);

struct FrameGenerationDispatch {
    FrameGenerationUniforms uniforms;
    std::array<std::uint32_t, 3> groups{};
};

[[nodiscard]] std::vector<FrameGenerationDispatch>
frame_generation_prepare_plan(const FrameGenerationLayout& layout,
                              const std::array<Float4, 4>& reprojection,
                              const FrameGenerationCamera& camera, bool still);
[[nodiscard]] std::vector<FrameGenerationDispatch>
frame_generation_plan(const FrameGenerationLayout& layout, const FrameGenerationCamera& camera,
                      bool reset);

}
