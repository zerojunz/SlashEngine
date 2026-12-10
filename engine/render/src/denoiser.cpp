#include "slash/render/denoiser.hpp"

#include "registry.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace slash::render {

Result<void> add_denoiser(DenoiserInfo info) {
    if (!detail::valid_name(info.name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a denoiser's name is lowercase letters, digits and underscores, not \"" +
                              info.name + "\"");
    }
    if (!info.make) {
        return make_error(ErrorCode::InvalidArgument,
                          "denoiser " + info.name + " makes nothing: it needs make");
    }
    // Looked up and added under one lock, so two threads can't both add a name.
    detail::Registry<DenoiserInfo>& added = detail::registry<DenoiserInfo>();
    const std::scoped_lock lock(added.mutex);
    if (std::ranges::any_of(added.added,
                            [&](const DenoiserInfo& other) { return other.name == info.name; })) {
        return make_error(ErrorCode::Conflict, "denoiser " + info.name + " already exists");
    }
    added.added.push_back(std::move(info));
    return {};
}

std::optional<DenoiserInfo> find_denoiser(std::string_view name) {
    detail::Registry<DenoiserInfo>& added = detail::registry<DenoiserInfo>();
    const std::scoped_lock lock(added.mutex);
    for (const DenoiserInfo& info : added.added) {
        if (info.name == name) {
            return info;
        }
    }
    return std::nullopt;
}

std::vector<std::string> denoiser_names() {
    std::vector<std::string> names;
    detail::Registry<DenoiserInfo>& added = detail::registry<DenoiserInfo>();
    const std::scoped_lock lock(added.mutex);
    names.reserve(added.added.size());
    for (const DenoiserInfo& info : added.added) {
        names.push_back(info.name);
    }
    return names;
}

void clear_added_denoisers() {
    detail::clear_added<DenoiserInfo>();
}

std::optional<DenoiserInfo> choose_denoiser(std::string_view name, const RenderDevice& device) {
    if (name.empty() || !device.ray_tracing()) {
        return std::nullopt;
    }
    std::optional<DenoiserInfo> info = find_denoiser(name);
    if (!info || (info->supports && !info->supports(device))) {
        return std::nullopt;
    }
    return info;
}

} // namespace slash::render
