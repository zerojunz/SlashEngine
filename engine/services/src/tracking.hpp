#pragma once

#include "slash/services/services.hpp"

#include <functional>

namespace slash::services::detail {

[[nodiscard]] bool tracking_available();
[[nodiscard]] TrackingStatus platform_tracking_status();
void request_platform_tracking(std::function<void(TrackingStatus status)> done);

}
