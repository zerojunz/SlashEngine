#pragma once

#include <cstdint>
#include <string>

namespace slash {

[[nodiscard]] std::string format_utc_time(std::int64_t unix_milliseconds);

}
