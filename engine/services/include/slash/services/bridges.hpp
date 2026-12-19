#pragma once

#include "slash/services/services.hpp"

#include <memory>
#include <string_view>

namespace slash::services {

#ifdef __ANDROID__
[[nodiscard]] std::unique_ptr<AdsBackend> java_ads_backend(std::string_view class_name);
[[nodiscard]] std::unique_ptr<AnalyticsBackend> java_analytics_backend(std::string_view class_name);
[[nodiscard]] std::unique_ptr<PurchasesBackend> java_purchases_backend(std::string_view class_name);
[[nodiscard]] std::unique_ptr<GamesBackend> java_games_backend(std::string_view class_name);
#endif

#ifdef __APPLE__
[[nodiscard]] std::unique_ptr<AdsBackend> objc_ads_backend(std::string_view class_name);
[[nodiscard]] std::unique_ptr<AnalyticsBackend> objc_analytics_backend(std::string_view class_name);
[[nodiscard]] std::unique_ptr<PurchasesBackend> objc_purchases_backend(std::string_view class_name);
[[nodiscard]] std::unique_ptr<GamesBackend> objc_games_backend(std::string_view class_name);
#endif

}
