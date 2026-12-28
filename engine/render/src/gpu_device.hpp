#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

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

void set_vertex_copy_pass_forced_for_test(bool forced) noexcept;
[[nodiscard]] bool vertex_copy_pass_forced_for_test() noexcept;
void set_vertex_stage_alloc_fail_for_test(bool fail) noexcept;
[[nodiscard]] bool vertex_stage_alloc_fail_for_test() noexcept;
#endif

}
