#pragma once

#include "slash/core/result.hpp"

#include <string>

namespace slash::exporter {

inline constexpr int kAndroidMinSdk = 30;
inline constexpr int kAndroidTargetSdk = 36;
inline constexpr int kAndroidMinBuildTools = 35;
inline constexpr int kAndroidMinNdk = 27;
inline constexpr int kAndroidMinJava = 17;

struct AndroidTools {
    std::string sdk;
    std::string ndk;
    std::string build_tools;
    std::string platform;
    std::string java_home;
};

struct AndroidSearch {
    std::string sdk;
    std::string ndk;
    std::string java_home;
};

[[nodiscard]] Result<AndroidTools> find_android_tools(const AndroidSearch& search = {});

}
