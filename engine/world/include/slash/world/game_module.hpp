#pragma once

#include "slash/core/api_hash.hpp"
#include "slash/core/reflect.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <string>
#include <vector>

namespace slash::world {

class GameModule {
public:
    struct SystemEntry {
        std::string name;
        System run;
        SystemOptions options;
    };

    template <reflect::Component T>
    ComponentType& add_component();

    void add_system(std::string name, System system, SystemOptions options = {});

    [[nodiscard]] ComponentRegistry& components() noexcept { return components_; }
    [[nodiscard]] std::vector<SystemEntry>& systems() noexcept { return systems_; }
    [[nodiscard]] const std::vector<std::string>& errors() const noexcept { return errors_; }

private:
    ComponentRegistry components_;
    std::vector<SystemEntry> systems_;
    std::vector<std::string> errors_;
};

template <reflect::Component T>
ComponentType& GameModule::add_component() {
    if (ComponentType* added = components_.find_mutable(reflect::type_name<T>());
        added != nullptr) {
        errors_.push_back("the component " + added->name() + " is registered twice");
        return *added;
    }
    return components_.add<T>();
}

using GameModuleFunction = void (*)(GameModule& game);

struct GameModuleAbi {
    const char* api;
    const char* compiler;
};

}

#define SLASH_GAME_MODULE_STRINGIFY_(value) #value
#define SLASH_GAME_MODULE_STRINGIFY(value) SLASH_GAME_MODULE_STRINGIFY_(value)

#if defined(__clang__)
#define SLASH_COMPILER_NAME "clang"
#elif defined(__GNUC__)
#define SLASH_COMPILER_NAME "gcc"
#elif defined(_MSC_VER)
#define SLASH_COMPILER_NAME                                                                        \
    "msvc, iterator debug level " SLASH_GAME_MODULE_STRINGIFY(_ITERATOR_DEBUG_LEVEL)
#else
#define SLASH_COMPILER_NAME "unknown"
#endif
#if defined(_LIBCPP_VERSION)
#define SLASH_COMPILER_ABI                                                                         \
    SLASH_COMPILER_NAME ", libc++ ABI " SLASH_GAME_MODULE_STRINGIFY(_LIBCPP_ABI_VERSION)
#elif defined(__GLIBCXX__) && defined(_GLIBCXX_DEBUG)
#define SLASH_COMPILER_ABI                                                                         \
    SLASH_COMPILER_NAME                                                                            \
    ", libstdc++ ABI " SLASH_GAME_MODULE_STRINGIFY(_GLIBCXX_USE_CXX11_ABI) " debug"
#elif defined(__GLIBCXX__)
#define SLASH_COMPILER_ABI                                                                         \
    SLASH_COMPILER_NAME ", libstdc++ ABI " SLASH_GAME_MODULE_STRINGIFY(_GLIBCXX_USE_CXX11_ABI)
#else
#define SLASH_COMPILER_ABI SLASH_COMPILER_NAME
#endif
#if defined(SLASH_REAL_T_IS_DOUBLE)
#define SLASH_COMPILER_ID SLASH_COMPILER_ABI ", double precision"
#else
#define SLASH_COMPILER_ID SLASH_COMPILER_ABI
#endif

#if defined(_WIN32)
#define SLASH_GAME_MODULE_EXPORT __declspec(dllexport)
#else
#define SLASH_GAME_MODULE_EXPORT __attribute__((visibility("default")))
#endif

// NOLINTBEGIN(bugprone-macro-parentheses): the argument is a parameter name
#define SLASH_GAME_MODULE(game)                                                                    \
    extern "C" SLASH_GAME_MODULE_EXPORT const ::slash::world::GameModuleAbi*                       \
    slash_game_module_abi() {                                                                      \
        static constexpr ::slash::world::GameModuleAbi kAbi{SLASH_API_HASH, SLASH_COMPILER_ID};    \
        return &kAbi;                                                                              \
    }                                                                                              \
    extern "C" SLASH_GAME_MODULE_EXPORT void slash_game_module(::slash::world::GameModule& game)
// NOLINTEND(bugprone-macro-parentheses)
