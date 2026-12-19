// such as clang-tidy, from compiling it without the SDK.
#ifdef SLASH_SDK_HELLO

#include "hello.h"

#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/services/services.hpp"

#include <memory>
#include <string_view>

namespace {

class HelloAnalytics final : public slash::services::AnalyticsBackend {
public:
    [[nodiscard]] std::string_view name() const override { return "hello"; }

    void start(const std::shared_ptr<slash::services::Reports>& ) override {
        hello_init(HELLO_APP_ID);
    }

    void log_event(std::string_view event, const slash::json::Value& params) override {
        slash::log::info("hello analytics event",
                         {{"event", event},
                          {"params", slash::json::write(params, slash::json::Style::Compact)},
                          {"sdk", hello_greeting()}});
    }
};

}

namespace hello {

void register_backends(slash::services::Backends& backends) {
    backends.analytics.push_back(std::make_unique<HelloAnalytics>());
}

}

#endif
