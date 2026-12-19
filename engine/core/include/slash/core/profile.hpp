#pragma once

// Zones and frame marks for the Tracy profiler (https://github.com/wolfpld/tracy)

#if defined(SLASH_TRACY)

#include <tracy/Tracy.hpp>

#define SLASH_PROFILE_ZONE(name) ZoneScopedN(name)
#define SLASH_PROFILE_ZONE_NAMED(name)                                                             \
    ZoneScoped;                                                                                    \
    ZoneName((name).data(), (name).size())
#define SLASH_PROFILE_FRAME() FrameMark
#define SLASH_PROFILE_THREAD(name) ::tracy::SetThreadName(name)

#else

#define SLASH_PROFILE_ZONE(name) static_cast<void>(0)
#define SLASH_PROFILE_ZONE_NAMED(name) static_cast<void>(0)
#define SLASH_PROFILE_FRAME() static_cast<void>(0)
#define SLASH_PROFILE_THREAD(name) static_cast<void>(0)

#endif
