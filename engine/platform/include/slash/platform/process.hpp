#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::platform {

struct ProcessOptions {
    std::string working_directory;
    std::vector<std::pair<std::string, std::string>> environment;
    std::string log_path;
    int tail_lines = 40;
    std::size_t max_line_length = 300;
    std::string input;
};

struct ProcessResult {
    int exit_code = 0;
    std::string tail;
};

[[nodiscard]] std::string environment_variable(const std::string& name);

[[nodiscard]] std::string slash_home();

[[nodiscard]] std::int64_t process_id();
[[nodiscard]] bool process_running(std::int64_t id);

[[nodiscard]] Result<void> open_url(const std::string& url);

[[nodiscard]] Result<ProcessResult> run_process(const std::vector<std::string>& args,
                                                const ProcessOptions& options = {});

class ChildProcess {
public:
    struct Impl;
    explicit ChildProcess(std::unique_ptr<Impl> impl);
    ~ChildProcess();
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ChildProcess(ChildProcess&&) = delete;
    ChildProcess& operator=(ChildProcess&&) = delete;

    [[nodiscard]] bool running() const;
    [[nodiscard]] std::string output() const;
    int stop();

private:
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::string engine_program(std::string_view name);

[[nodiscard]] Result<std::unique_ptr<ChildProcess>>
start_process(const std::vector<std::string>& args, const ProcessOptions& options = {});

[[nodiscard]] Result<std::int64_t> start_detached(const std::vector<std::string>& args,
                                                  const ProcessOptions& options = {});

namespace detail {
[[nodiscard]] std::vector<std::string> in_folder(const std::vector<std::string>& args,
                                                 const std::string& folder);
}

}
