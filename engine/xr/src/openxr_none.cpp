#include "slash/xr/openxr.hpp"

namespace slash::xr {

bool openxr_available() {
    return false;
}

void set_openxr_runtime(std::string_view ) {}

Result<std::vector<std::string>> openxr_runtime_extensions() {
    return make_error(ErrorCode::NotFound, "OpenXR: this platform's build has no OpenXR loader");
}

std::shared_ptr<Interface> make_openxr_interface() {
    return nullptr;
}

const OpenXRInfo* openxr_info(const Interface& ) {
    return nullptr;
}

Result<OpenXRDevice> prepare_openxr_device(world::World& , std::string_view ) {
    return make_error(ErrorCode::NotFound, "OpenXR: this platform's build has no OpenXR loader");
}

Result<void> use_openxr_interface(world::World& , render::RenderDevice* ) {
    return make_error(ErrorCode::NotFound, "OpenXR: this platform's build has no OpenXR loader");
}

Result<OpenXRFrame> begin_openxr_frame(world::World& ) {
    return OpenXRFrame{};
}

Result<void> end_openxr_frame(world::World& ) {
    return {};
}

}
