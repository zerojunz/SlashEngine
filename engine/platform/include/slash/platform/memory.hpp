#pragma once

#include <cstdint>

namespace slash::platform {

struct ProcessMemory {
    std::uint64_t resident = 0;
    std::uint64_t peak = 0;
};

[[nodiscard]] ProcessMemory process_memory();

}
