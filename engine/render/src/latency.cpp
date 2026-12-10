#include "slash/render/latency.hpp"

#include "registry.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace slash::render {

std::string_view latency_marker_name(LatencyMarker marker) {
    switch (marker) {
    case LatencyMarker::SimulationStart:
        return "simulation_start";
    case LatencyMarker::SimulationEnd:
        return "simulation_end";
    case LatencyMarker::RenderSubmitStart:
        return "render_submit_start";
    case LatencyMarker::RenderSubmitEnd:
        return "render_submit_end";
    case LatencyMarker::PresentStart:
        return "present_start";
    case LatencyMarker::PresentEnd:
        return "present_end";
    case LatencyMarker::InputSample:
        return "input_sample";
    }
    return "input_sample";
}

Result<void> add_latency_reducer(LatencyReducerInfo info) {
    if (!detail::valid_name(info.name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a latency reducer's name is lowercase letters, digits and "
                          "underscores, not \"" +
                              info.name + "\"");
    }
    if (!info.make) {
        return make_error(ErrorCode::InvalidArgument,
                          "latency reducer " + info.name + " makes nothing: it needs make");
    }
    // Looked up and added under one lock, so two threads can't both add a name.
    detail::Registry<LatencyReducerInfo>& added = detail::registry<LatencyReducerInfo>();
    const std::scoped_lock lock(added.mutex);
    if (std::ranges::any_of(added.added, [&](const LatencyReducerInfo& other) {
            return other.name == info.name;
        })) {
        return make_error(ErrorCode::Conflict, "latency reducer " + info.name + " already exists");
    }
    added.added.push_back(std::move(info));
    return {};
}

std::optional<LatencyReducerInfo> find_latency_reducer(std::string_view name) {
    detail::Registry<LatencyReducerInfo>& added = detail::registry<LatencyReducerInfo>();
    const std::scoped_lock lock(added.mutex);
    for (const LatencyReducerInfo& info : added.added) {
        if (info.name == name) {
            return info;
        }
    }
    return std::nullopt;
}

std::vector<std::string> latency_reducer_names() {
    std::vector<std::string> names;
    detail::Registry<LatencyReducerInfo>& added = detail::registry<LatencyReducerInfo>();
    const std::scoped_lock lock(added.mutex);
    names.reserve(added.added.size());
    for (const LatencyReducerInfo& info : added.added) {
        names.push_back(info.name);
    }
    return names;
}

void clear_added_latency_reducers() {
    detail::clear_added<LatencyReducerInfo>();
}

Result<std::unique_ptr<LatencyReducer>> make_latency_reducer(std::string_view name,
                                                             const RenderDevice& device) {
    if (name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "no latency reducer is named");
    }
    const std::optional<LatencyReducerInfo> info = find_latency_reducer(name);
    if (!info) {
        return make_error(ErrorCode::NotFound, "no latency reducer is named " + std::string(name) +
                                                   ": an SDK package's register function adds it");
    }
    if (info->supports && !info->supports(device)) {
        return make_error(ErrorCode::PlatformFailure,
                          "latency reducer " + info->name + " doesn't run on the " +
                              std::string(backend_name(device.backend())) + " device here");
    }
    std::unique_ptr<LatencyReducer> made = info->make(device.native_device());
    if (made == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "latency reducer " + info->name + " made nothing");
    }
    return made;
}

} // namespace slash::render
