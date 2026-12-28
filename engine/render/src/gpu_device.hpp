#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#ifdef SLASH_RENDER_TEST_HOOKS
#include "frame_graph.hpp"
#endif

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render::detail {

[[nodiscard]] Result<std::unique_ptr<RenderDevice>> create_gpu_device(const DeviceOptions& options);

[[nodiscard]] bool gpu_backend_works(const std::string& driver);

[[nodiscard]] Error sdl_error(std::string_view what);

[[nodiscard]] Result<void> init_video();

#ifdef SLASH_RENDER_TEST_HOOKS
struct SmallTriangleProbe {
    bool available = false;
    bool force_sparse = false;
    bool reject_buffers = false;
    std::uint32_t dispatches = 0;
    std::uint32_t flag_words = 0;
    std::vector<std::uint32_t> flags;
    std::vector<std::uint32_t> arguments;
    std::vector<std::uint64_t> keys;
};
inline thread_local SmallTriangleProbe* small_triangle_probe = nullptr;

struct GpuGraphProbe {
    GpuGraphProbe() noexcept;
    ~GpuGraphProbe();
    GpuGraphProbe(const GpuGraphProbe&) = delete;
    GpuGraphProbe& operator=(const GpuGraphProbe&) = delete;
    GpuGraphProbe(GpuGraphProbe&&) = delete;
    GpuGraphProbe& operator=(GpuGraphProbe&&) = delete;

    enum class Failure : std::uint8_t {
        None,
        Allocation,
        Effect,
        StageCopy,
        History,
        MeshPipeline,
        MeshBlendPipeline
    };
    Failure failure = Failure::None;
    bool reject(Failure point) noexcept {
        if (failure != point) {
            return false;
        }
        failure = Failure::None;
        return true;
    }
    std::uint32_t texture_creations = 0;
    std::uint32_t live_frames = 0;
    void* prepass_depth = nullptr;
    void* scene_depth = nullptr;
    std::vector<void*> world_images;
    std::vector<void*> visibility_images;
    std::uint32_t depth_bindings = 0;
    std::uint32_t normal_bindings = 0;
    std::uint32_t target_history_maps = 0;
    std::uint32_t compositor_history_maps = 0;
    FrameGraphReport report;

private:
    GpuGraphProbe* previous_ = nullptr;
};

[[nodiscard]] GpuGraphProbe* active_graph_probe() noexcept;
[[nodiscard]] FrameGraphReport software_graph_report(const RenderDevice& device);

void set_vertex_copy_pass_forced_for_test(bool forced) noexcept;
[[nodiscard]] bool vertex_copy_pass_forced_for_test() noexcept;
void set_vertex_stage_alloc_fail_for_test(bool fail) noexcept;
[[nodiscard]] bool vertex_stage_alloc_fail_for_test() noexcept;
#endif

}
