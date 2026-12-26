// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <memory>

namespace slash::render::detail {

[[nodiscard]] Result<std::unique_ptr<RenderDevice>> create_gl_device(const DeviceOptions& options);

[[nodiscard]] bool gl_library_loads();

#ifdef SLASH_RENDER_TEST_HOOKS
struct GlInstancingCounters {
    std::uint64_t camera_scalar_draws = 0;
    std::uint64_t camera_instanced_draws = 0;
    std::uint64_t camera_instances_drawn = 0;
    std::uint64_t shadow_scalar_draws = 0;
    std::uint64_t shadow_instanced_draws = 0;
    std::uint64_t shadow_instances_drawn = 0;
    std::uint64_t mesh_pass_scalar_draws = 0;
    std::uint64_t mesh_pass_instanced_draws = 0;
    std::uint64_t mesh_pass_instances_drawn = 0;
    std::uint64_t fallback_events = 0;
};

void reset_gl_instancing_counters_for_test() noexcept;
[[nodiscard]] GlInstancingCounters gl_instancing_counters_for_test() noexcept;
void set_gl_instancing_disabled_for_test(bool disabled) noexcept;
[[nodiscard]] bool gl_instancing_disabled_for_test() noexcept;
void set_gl_instancing_program_fail_for_test(bool fail) noexcept;
[[nodiscard]] bool gl_instancing_program_fail_for_test() noexcept;
#endif

}
