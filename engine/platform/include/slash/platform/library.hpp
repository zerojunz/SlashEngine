#pragma once

#include "slash/core/result.hpp"

#include <string>

namespace slash::platform {

class SharedLibrary {
public:
    using Function = void (*)();

    [[nodiscard]] static Result<SharedLibrary> open(const std::string& path);

    [[nodiscard]] Function symbol(const char* name) const;
    void unload();

private:
    explicit SharedLibrary(void* handle) : handle_(handle) {}

    void* handle_ = nullptr;
};

[[nodiscard]] bool can_load_libraries();

[[nodiscard]] const void* image_of(const void* address);

}
