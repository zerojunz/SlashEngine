#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Child processes, for tools that drive other programs (CMake during an export, for example).
// Not available on the web or on phones.
namespace slash::platform {

struct ProcessOptions {
    // Where the child starts; empty means the current directory.
    std::string working_directory;
    // Variables set for the child on top of this process's environment.
    std::vector<std::pair<std::string, std::string>> environment;
    // The child's stdout and stderr are appended to this file; empty discards them.
    std::string log_path;
    // How many trailing lines of output to keep in ProcessResult::tail.
    int tail_lines = 40;
    // The longest line the tail keeps whole; longer ones keep their start, then "...".
    // 0 keeps every line whole, for output read as data, such as a game's JSON summary.
    std::size_t max_line_length = 300;
    // Written to the child's standard input, which is then closed, before its output is read;
    // keep it short, such as answers to its prompts. Empty gives the child no input.
    std::string input;
};

struct ProcessResult {
    int exit_code = 0;
    // The last lines the child printed, for error reports.
    std::string tail;
};

// The value of an environment variable of this process, or "" if it is not set. Names are
// case-sensitive on every platform.
[[nodiscard]] std::string environment_variable(const std::string& name);

// The folder SlashEngine keeps a person's own files in, across projects (the project history's
// machine ID; the asset library, autopilot and exports still find theirs under $HOME/.slash
// themselves): $SLASH_HOME, else .slash in the home folder ($HOME, %USERPROFILE% on Windows),
// with '/' separators and no trailing one. "" when neither variable is set.
[[nodiscard]] std::string slash_home();

// This process's ID, as the system numbers it.
[[nodiscard]] std::int64_t process_id();
// Whether a process with this ID is running on this machine. Always false on the web, which has
// no processes to ask about.
[[nodiscard]] bool process_running(std::int64_t id);

// Opens a link in the system's web browser (SDL_OpenURL). Fails
// where there is no browser to open it in.
[[nodiscard]] Result<void> open_url(const std::string& url);

// Runs a program to completion. args[0] is the program, found on PATH if it has no directory.
// Fails only if the program could not be started; a nonzero exit code is a successful result.
[[nodiscard]] Result<ProcessResult> run_process(const std::vector<std::string>& args,
                                                const ProcessOptions& options = {});

// A program running beside this one, such as a local server a tool talks to. What it prints is
// read as it comes, so it never blocks on a full pipe, and appended to the options' log file.
// Destroying it stops the program.
class ChildProcess {
public:
    struct Impl;
    explicit ChildProcess(std::unique_ptr<Impl> impl);
    ~ChildProcess();
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ChildProcess(ChildProcess&&) = delete;
    ChildProcess& operator=(ChildProcess&&) = delete;

    // Whether it is still running.
    [[nodiscard]] bool running() const;
    // What it has printed so far: the first 64 KiB, then its last lines (the options'
    // tail_lines).
    [[nodiscard]] std::string output() const;
    // Kills it if it is still running, waits for it to end and returns its exit code.
    int stop();

private:
    std::unique_ptr<Impl> impl_;
};

// One of the engine's programs, such as "slash-cli": beside this one (as an install puts them),
// else in the build tree's tools/<name> folder beside this program's, else the bare name, for
// PATH to find. ".exe" is added on Windows.
[[nodiscard]] std::string engine_program(std::string_view name);

// Starts a program and returns at once. args[0] is found as run_process finds it.
[[nodiscard]] Result<std::unique_ptr<ChildProcess>>
start_process(const std::vector<std::string>& args, const ProcessOptions& options = {});

// Starts a program of its own, such as another editor window, which goes on after this one ends:
// its output goes nowhere and the options' input and log are not used. Returns its process ID,
// for process_running.
[[nodiscard]] Result<std::int64_t> start_detached(const std::vector<std::string>& args,
                                                  const ProcessOptions& options = {});

namespace detail {
// args run in folder by a shell that changes to it first, as processes start where the system
// can't start a program in another folder (glibc before 2.29). POSIX only.
[[nodiscard]] std::vector<std::string> in_folder(const std::vector<std::string>& args,
                                                 const std::string& folder);
} // namespace detail

} // namespace slash::platform
