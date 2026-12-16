#include "slash/platform/process.hpp"

#include "slash/core/log.hpp"
#include "slash/platform/file.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ; // NOLINT(readability-redundant-declaration): macOS doesn't declare it
#endif

namespace slash::platform {
namespace {

// Keeps the last lines of a stream without holding all of it.
class Tail {
public:
    explicit Tail(int lines, std::size_t max_line = 300)
        : lines_(std::max(lines, 0)), max_line_(max_line) {}

    void append(const char* data, std::size_t size) {
        text_.append(data, size);
        constexpr std::size_t kKeep = std::size_t{64} * 1024;
        if (text_.size() > 2 * kKeep) {
            text_.erase(0, text_.size() - kKeep);
        }
    }

    [[nodiscard]] std::string lines() const {
        std::size_t end = text_.size();
        while (end > 0 && (text_[end - 1] == '\n' || text_[end - 1] == '\r')) {
            --end;
        }
        std::size_t start = end;
        for (int found = 0; found < lines_ && start > 0;) {
            --start;
            if (text_[start] == '\n' && ++found == lines_) {
                ++start;
                break;
            }
        }
        // Minified scripts and compiler commands make very long lines; keep the start of each,
        // unless the caller reads the lines as data.
        std::string out;
        while (start < end) {
            std::size_t line_end = text_.find('\n', start);
            if (line_end == std::string::npos || line_end > end) {
                line_end = end;
            }
            if (!out.empty()) {
                out += '\n';
            }
            if (max_line_ != 0 && line_end - start > max_line_) {
                out.append(text_, start, max_line_);
                out += "...";
            } else {
                out.append(text_, start, line_end - start);
            }
            start = line_end + 1;
        }
        return out;
    }

private:
    int lines_;
    std::size_t max_line_;
    std::string text_;
};

// Writes a process's input and closes it, so the process reads to its end. A write can fall short
// while the process hasn't read yet, so it waits for room; one that fails stops early.
void write_input(SDL_Process* process, std::string_view input) {
    SDL_IOStream* stream = SDL_GetProcessInput(process);
    if (stream == nullptr) {
        return;
    }
    std::size_t written = 0;
    while (written < input.size()) {
        const std::size_t wrote =
            SDL_WriteIO(stream, input.data() + written, input.size() - written);
        written += wrote;
        if (wrote == 0) {
            if (SDL_GetIOStatus(stream) != SDL_IO_STATUS_NOT_READY) {
                log::warn(
                    "could not write a process's input",
                    {{"written", written}, {"size", input.size()}, {"error", SDL_GetError()}});
                break;
            }
            SDL_Delay(1);
        }
    }
    SDL_CloseIO(stream); // also clears it from the process's properties
}

// glibc added posix_spawn_file_actions_addchdir_np in 2.29, and SDL built against an older one
// (the Linux tools are, to run on glibc 2.28) can't start a program in another folder, so a
// shell changes to it first.
#if defined(__GLIBC__) && (__GLIBC__ < 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 29))
constexpr bool kSpawnSetsFolder = false;
#else
constexpr bool kSpawnSetsFolder = true;
#endif

// Starts a program with its stdout and stderr in one pipe this process reads, and its stdin
// given the options' input, if any.
Result<SDL_Process*> create_process(const std::vector<std::string>& given,
                                    const ProcessOptions& options, bool background = false) {
    if (given.empty()) {
        return make_error(ErrorCode::InvalidArgument, "a process needs a program to run");
    }
    const bool shell_sets_folder = !kSpawnSetsFolder && !options.working_directory.empty();
    const std::vector<std::string> args =
        shell_sets_folder ? detail::in_folder(given, options.working_directory) : given;
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);

    SDL_Environment* environment = nullptr;
    if (!options.environment.empty()) {
        environment = SDL_CreateEnvironment(true);
        for (const auto& [name, value] : options.environment) {
            SDL_SetEnvironmentVariable(environment, name.c_str(), value.c_str(), true);
        }
    }

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           reinterpret_cast<void*>(argv.data()));
    if (environment != nullptr) {
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment);
    }
    if (!options.working_directory.empty() && !shell_sets_folder) {
        SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING,
                              options.working_directory.c_str());
    }
    if (background) {
        // Its own: no pipes to this process, and it outlives it.
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
    } else {
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,
                              options.input.empty() ? SDL_PROCESS_STDIO_NULL
                                                    : SDL_PROCESS_STDIO_APP);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    }
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(environment);
    if (process == nullptr) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not start \"" + given[0] + "\": " + SDL_GetError());
    }
    if (!options.input.empty() && !background) {
        write_input(process, options.input);
    }
    return process;
}

// Reads a process's output until it ends, or until it has exited and what it wrote is read,
// handing each piece to sink. A program it left running may hold the pipe open (Unreal Editor's
// trace server does), so the end of the output can come long after the process does.
template <typename Sink>
void read_output(SDL_Process* process, Sink&& sink) {
    SDL_IOStream* output = SDL_GetProcessOutput(process);
    std::array<char, 4096> buffer{};
    bool exited = false;
    for (;;) {
        const std::size_t read = SDL_ReadIO(output, buffer.data(), buffer.size());
        if (read > 0) {
            sink(buffer.data(), read);
            continue;
        }
        if (SDL_GetIOStatus(output) != SDL_IO_STATUS_NOT_READY || exited) {
            break; // the end of the output, an error, or all it wrote before it exited
        }
        // Whatever it wrote before exiting is in the pipe, so one more pass reads it.
        exited = SDL_WaitProcess(process, false, nullptr);
        if (!exited) {
            SDL_Delay(1);
        }
    }
}

} // namespace

std::vector<std::string> detail::in_folder(const std::vector<std::string>& args,
                                           const std::string& folder) {
    // The shell's $0 is the folder and "$@" the program and its arguments, so none of them is
    // ever read as shell code.
    std::vector<std::string> wrapped = {"/bin/sh", "-c", R"(cd -- "$0" && exec "$@")", folder};
    wrapped.insert(wrapped.end(), args.begin(), args.end());
    return wrapped;
}

std::string environment_variable(const std::string& name) {
    const char* value = SDL_getenv(name.c_str());
    return value == nullptr ? std::string() : std::string(value);
}

std::string slash_home() {
    // A folder as given, with '/' separators and no trailing one.
    const auto tidy = [](std::string folder) {
        std::ranges::replace(folder, '\\', '/');
        while (folder.size() > 1 && folder.back() == '/') {
            folder.pop_back();
        }
        return folder;
    };
    if (std::string folder = environment_variable("SLASH_HOME"); !folder.empty()) {
        return tidy(std::move(folder));
    }
#if defined(_WIN32)
    std::string home = environment_variable("USERPROFILE");
#else
    std::string home = environment_variable("HOME");
#endif
    if (home.empty()) {
        return {};
    }
    home = tidy(std::move(home));
    return home + (home.ends_with('/') ? ".slash" : "/.slash");
}

Result<ProcessResult> run_process(const std::vector<std::string>& args,
                                  const ProcessOptions& options) {
    auto created = create_process(args, options);
    if (!created) {
        return created.error();
    }
    SDL_Process* process = created.value();

    SDL_IOStream* log = nullptr;
    if (!options.log_path.empty()) {
        log = SDL_IOFromFile(options.log_path.c_str(), "ab");
    }
    Tail tail(options.tail_lines, options.max_line_length);
    read_output(process, [&](const char* data, std::size_t size) {
        tail.append(data, size);
        if (log != nullptr) {
            SDL_WriteIO(log, data, size);
        }
    });
    if (log != nullptr) {
        SDL_CloseIO(log);
    }

    ProcessResult result;
    SDL_WaitProcess(process, true, &result.exit_code);
    SDL_DestroyProcess(process);
    result.tail = tail.lines();
    return result;
}

struct ChildProcess::Impl {
    SDL_Process* process = nullptr;
    SDL_IOStream* log = nullptr;
    std::thread reader;
    std::atomic<bool> ended{false};
    mutable std::mutex mutex;
    std::string start; // the first kStartBytes of its output
    Tail tail{40};
    int exit_code = 0;
    bool stopped = false;

    static constexpr std::size_t kStartBytes = std::size_t{64} * 1024;
};

ChildProcess::ChildProcess(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ChildProcess::~ChildProcess() {
    stop();
}

bool ChildProcess::running() const {
    return !impl_->ended.load();
}

std::string ChildProcess::output() const {
    const std::scoped_lock lock(impl_->mutex);
    if (impl_->start.size() < Impl::kStartBytes) {
        return impl_->start;
    }
    return impl_->start + "\n...\n" + impl_->tail.lines();
}

int ChildProcess::stop() {
    Impl& impl = *impl_;
    if (impl.stopped) {
        return impl.exit_code;
    }
    impl.stopped = true;
    if (!impl.ended.load()) {
        SDL_KillProcess(impl.process, true);
    }
    impl.reader.join();
    SDL_WaitProcess(impl.process, true, &impl.exit_code);
    SDL_DestroyProcess(impl.process);
    if (impl.log != nullptr) {
        SDL_CloseIO(impl.log);
    }
    return impl.exit_code;
}

Result<std::unique_ptr<ChildProcess>> start_process(const std::vector<std::string>& args,
                                                    const ProcessOptions& options) {
    auto created = create_process(args, options);
    if (!created) {
        return created.error();
    }
    auto impl = std::make_unique<ChildProcess::Impl>();
    impl->process = created.value();
    impl->tail = Tail(options.tail_lines, options.max_line_length);
    if (!options.log_path.empty()) {
        impl->log = SDL_IOFromFile(options.log_path.c_str(), "ab");
    }
    ChildProcess::Impl* shared = impl.get();
    impl->reader = std::thread([shared] {
        read_output(shared->process, [shared](const char* data, std::size_t size) {
            {
                const std::scoped_lock lock(shared->mutex);
                const std::size_t room =
                    ChildProcess::Impl::kStartBytes -
                    std::min(shared->start.size(), ChildProcess::Impl::kStartBytes);
                shared->start.append(data, std::min(size, room));
                shared->tail.append(data, size);
            }
            if (shared->log != nullptr) {
                SDL_WriteIO(shared->log, data, size);
            }
        });
        shared->ended.store(true);
    });
    return std::make_unique<ChildProcess>(std::move(impl));
}

std::int64_t process_id() {
#if defined(_WIN32)
    return static_cast<std::int64_t>(GetCurrentProcessId());
#elif defined(__EMSCRIPTEN__)
    return 1;
#else
    return static_cast<std::int64_t>(getpid());
#endif
}

Result<void> open_url(const std::string& url) {
    if (!SDL_OpenURL(url.c_str())) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("could not open the link: ") + SDL_GetError());
    }
    return {};
}

bool process_running(std::int64_t id) {
    if (id <= 0) {
        return false;
    }
#if defined(_WIN32)
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(id));
    if (process == nullptr) {
        // A process this one may not open is still running.
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD code = 0;
    const bool running = GetExitCodeProcess(process, &code) != 0 && code == STILL_ACTIVE;
    CloseHandle(process);
    return running;
#elif defined(__EMSCRIPTEN__)
    return false;
#else
    // Signal 0 checks the process exists; EPERM means it does, under another user.
    return kill(static_cast<pid_t>(id), 0) == 0 || errno == EPERM;
#endif
}

Result<std::int64_t> start_detached(const std::vector<std::string>& args,
                                    const ProcessOptions& options) {
#if defined(_WIN32)
    auto created = create_process(args, options, true);
    if (!created) {
        return created.error();
    }
    SDL_Process* process = created.value();
    const std::int64_t id =
        SDL_GetNumberProperty(SDL_GetProcessProperties(process), SDL_PROP_PROCESS_PID_NUMBER, 0);
    // Forgets it, which leaves it running.
    SDL_DestroyProcess(process);
    return id;
#elif defined(__EMSCRIPTEN__)
    (void)args;
    (void)options;
    return make_error(ErrorCode::PlatformFailure, "the web has no processes to start");
#else
    // SDL's background processes don't report their ID on macOS (it forks, and the ID is set
    // in the child), so this forks itself: the child starts a session of its own, starts the
    // program and sends its ID back through a pipe, then exits, leaving the program to init.
    if (args.empty()) {
        return make_error(ErrorCode::InvalidArgument, "a process needs a program to run");
    }
    std::vector<std::string> variables;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
        const std::string_view variable(*entry);
        const std::string_view name = variable.substr(0, variable.find('='));
        const bool replaced = std::any_of(options.environment.begin(), options.environment.end(),
                                          [&](const auto& set) { return set.first == name; });
        if (!replaced) {
            variables.emplace_back(variable);
        }
    }
    for (const auto& [name, value] : options.environment) {
        std::string variable = name;
        variable += '=';
        variable += value;
        variables.push_back(std::move(variable));
    }
    std::vector<std::string> owned = args;
    std::vector<char*> argv;
    argv.reserve(owned.size() + 1);
    for (std::string& arg : owned) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    std::vector<char*> envp;
    envp.reserve(variables.size() + 1);
    for (std::string& variable : variables) {
        envp.push_back(variable.data());
    }
    envp.push_back(nullptr);

    std::array<int, 2> pipe_ends{-1, -1};
    if (pipe(pipe_ends.data()) != 0) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not make a pipe to start \"" + args[0] + "\"");
    }
    for (const int end : pipe_ends) {
        (void)fcntl(end, F_SETFD, FD_CLOEXEC); // the program keeps neither end
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    const pid_t child = fork();
    if (child == 0) {
        setsid();
        pid_t started = -1;
        if (options.working_directory.empty() || chdir(options.working_directory.c_str()) == 0) {
            if (posix_spawnp(&started, argv[0], &actions, nullptr, argv.data(), envp.data()) != 0) {
                started = -1;
            }
        }
        // GCC warns on a (void) cast of write, so the result is kept and dropped.
        const ssize_t sent = write(pipe_ends[1], &started, sizeof(started));
        (void)sent;
        _exit(0);
    }
    close(pipe_ends[1]);
    pid_t started = -1;
    ssize_t got = -1;
    if (child > 0) {
        do {
            got = read(pipe_ends[0], &started, sizeof(started));
        } while (got < 0 && errno == EINTR);
        int status = 0;
        pid_t waited = -1;
        do {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
    }
    close(pipe_ends[0]);
    posix_spawn_file_actions_destroy(&actions);
    if (got != static_cast<ssize_t>(sizeof(started)) || started <= 0) {
        return make_error(ErrorCode::PlatformFailure, "could not start \"" + args[0] + "\"");
    }
    return static_cast<std::int64_t>(started);
#endif
}

std::string engine_program(std::string_view name) {
#ifdef _WIN32
    std::string file = std::string(name) + ".exe";
#else
    std::string file(name);
#endif
    const std::filesystem::path self = executable_path();
    if (!self.empty()) {
        const std::filesystem::path folder = self.parent_path();
        for (const std::filesystem::path& candidate :
             {folder / file, folder.parent_path() / std::string(name) / file}) {
            std::error_code error;
            if (std::filesystem::is_regular_file(candidate, error)) {
                return candidate.string();
            }
        }
    }
    return file;
}

} // namespace slash::platform
