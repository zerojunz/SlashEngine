#include "slash/scene3d/face_base.hpp"

#include "slash/core/log.hpp"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <utility>

namespace slash::scene3d {
namespace {

std::mutex& source_mutex() {
    static std::mutex mutex;
    return mutex;
}

FaceBaseSource& source_slot() {
    static FaceBaseSource slot;
    return slot;
}

std::atomic<bool>& warned_missing() {
    static std::atomic<bool> warned{false};
    return warned;
}

bool env_forces_stand_in() {
    const char* value = std::getenv("SLASH_FACE_DATA");
    return value != nullptr && std::string_view(value) == "stand_in";
}

}

std::size_t FaceBase::vertex_count() const {
    if (rest.meshes.empty()) {
        return 0;
    }
    std::size_t total = 0;
    for (const ModelSurface& surface : rest.meshes[0].surfaces) {
        total += surface.vertices.size();
    }
    return total;
}

void set_face_base_source(FaceBaseSource source) {
    std::scoped_lock lock(source_mutex());
    source_slot() = std::move(source);
    warned_missing().store(false, std::memory_order_relaxed);
}

Result<std::shared_ptr<const FaceBase>> face_base(bool force_stand_in) {
    if (force_stand_in || env_forces_stand_in()) {
        return stand_in_base();
    }
    FaceBaseSource source;
    {
        std::scoped_lock lock(source_mutex());
        source = source_slot();
    }
    if (source) {
        return source();
    }
    if (!warned_missing().exchange(true, std::memory_order_relaxed)) {
        log::warn("face_data_missing",
                  {{"hint", "install face data with slash-cli data install face"}});
    }
    return stand_in_base();
}

}
