#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace slash::command {
class Session;
}

namespace slash::autopilot {

inline constexpr int kProtocol = 1;
inline constexpr std::string_view kDefaultUrl = "ws://127.0.0.1:8765/v1/bridge";

[[nodiscard]] std::string settings_folder();
[[nodiscard]] std::string find_url(std::string_view given = {});
[[nodiscard]] std::string find_token(std::string_view given = {});
[[nodiscard]] bool default_share();

class Transport {
public:
    enum class State : std::uint8_t { Connecting, Open, Closed };

    Transport() = default;
    virtual ~Transport() = default;
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    virtual void poll() = 0;
    [[nodiscard]] virtual State state() const = 0;
    virtual std::optional<std::string> receive() = 0;
    virtual bool send(std::string_view text) = 0;
    [[nodiscard]] virtual std::string address() const = 0;
};

[[nodiscard]] Result<std::unique_ptr<Transport>> connect_websocket(std::string_view url,
                                                                   std::string_view token);

using Connector = std::function<Result<std::unique_ptr<Transport>>()>;
[[nodiscard]] Connector websocket_connector(std::string url = {}, std::string token = {});

struct Options {
    json::Value run;
    std::string report_dir;
    double connect_timeout = 120.0;
    bool stay_open = false;
    bool share = false;
    bool media = true;
    std::function<double()> clock;
};

class Bridge {
public:
    Bridge(command::Session& session, Connector connect, Options options);
    ~Bridge();
    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    void poll(double tick_seconds);

    [[nodiscard]] bool welcomed() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] int exit_code() const;
    [[nodiscard]] const std::string& report_dir() const;
    [[nodiscard]] const json::Value& result() const;
    [[nodiscard]] const std::string& problem() const;

    struct State;

private:
    std::unique_ptr<State> state_;
};

}
