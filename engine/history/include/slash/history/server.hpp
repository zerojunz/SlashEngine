#pragma once

#include "slash/core/result.hpp"

#include <memory>
#include <string>

namespace slash::history {

struct HistoryServerOptions {
    std::string dir;
    std::string host = "127.0.0.1";
    int port = 0;
    std::string token;
};

class HistoryServer {
public:
    [[nodiscard]] static Result<std::unique_ptr<HistoryServer>> start(HistoryServerOptions options);
    ~HistoryServer();

    HistoryServer(const HistoryServer&) = delete;
    HistoryServer& operator=(const HistoryServer&) = delete;
    HistoryServer(HistoryServer&&) = delete;
    HistoryServer& operator=(HistoryServer&&) = delete;

    [[nodiscard]] const std::string& url() const noexcept;
    [[nodiscard]] const std::string& token() const noexcept;
    [[nodiscard]] const std::string& dir() const noexcept;
    [[nodiscard]] int port() const noexcept;

    void stop();

private:
    struct Impl;
    explicit HistoryServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}
