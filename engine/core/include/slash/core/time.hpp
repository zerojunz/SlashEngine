#pragma once

#include <cstdint>
#include <string>

// Times shared by the work journal and project history.
namespace slash {

// A UTC time to the millisecond as the journals write it: "2026-11-22T13:05:03.120Z".
[[nodiscard]] std::string format_utc_time(std::int64_t unix_milliseconds);

} // namespace slash
