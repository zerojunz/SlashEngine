#pragma once

#include "slash/core/result.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::render {

enum class LatencyMarker : std::uint8_t {
    SimulationStart,
    SimulationEnd,
    RenderSubmitStart,
    RenderSubmitEnd,
    PresentStart,
    PresentEnd,
    InputSample,
};

[[nodiscard]] std::string_view latency_marker_name(LatencyMarker marker);

class LatencyReducer {
public:
    LatencyReducer() = default;
    LatencyReducer(const LatencyReducer&) = delete;
    LatencyReducer& operator=(const LatencyReducer&) = delete;
    LatencyReducer(LatencyReducer&&) = delete;
    LatencyReducer& operator=(LatencyReducer&&) = delete;
    virtual ~LatencyReducer() = default;

    virtual void sleep(std::uint64_t frame) = 0;
    virtual void mark(LatencyMarker marker, std::uint64_t frame) = 0;
};

struct LatencyReducerInfo {
    std::string name;
    // NOLINTNEXTLINE(readability-redundant-member-init): a call may leave it out
    std::function<bool(const RenderDevice& device)> supports{};
    // NOLINTNEXTLINE(readability-redundant-member-init): a call may leave it out
    std::function<std::unique_ptr<LatencyReducer>(const NativeDevice& device)> make{};
};

[[nodiscard]] Result<void> add_latency_reducer(LatencyReducerInfo info);
[[nodiscard]] std::optional<LatencyReducerInfo> find_latency_reducer(std::string_view name);
[[nodiscard]] std::vector<std::string> latency_reducer_names();
void clear_added_latency_reducers();

[[nodiscard]] Result<std::unique_ptr<LatencyReducer>>
make_latency_reducer(std::string_view name, const RenderDevice& device);

}
