#include "slash/platform/crash.hpp"

#include "slash/core/log.hpp"
#include "slash/core/version.hpp"
#include "slash/platform/platform.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// windows.h first: the C runtime's signal and process headers after it.
#include <csignal>
#include <process.h>
#define SLASH_CRASH_WINDOWS 1
#elif !defined(__EMSCRIPTEN__)
#include <csignal>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ucontext.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <execinfo.h>
#else
#include <unwind.h>
#endif
#define SLASH_CRASH_POSIX 1
#endif

// Everything a crash runs is written for a process that may be broken: no allocation, no locks,
// fixed buffers filled at install and as log lines pass, and the report built in a static buffer
// and written with the system's own calls.
namespace slash::platform {
namespace {

constexpr std::size_t kMaxLines = 64;
constexpr std::size_t kLineBytes = 480;
constexpr std::size_t kTextBytes = 1024;
constexpr std::size_t kMaxFrames = 64;
constexpr std::size_t kReportBytes = std::size_t{128} * 1024;

// A string kept in a fixed buffer, cut to fit.
struct Text {
    std::array<char, kTextBytes> chars{};
    std::size_t size = 0;

    void set(std::string_view text) {
        size = std::min(text.size(), chars.size());
        std::memcpy(chars.data(), text.data(), size);
    }
    [[nodiscard]] std::string_view view() const { return {chars.data(), size}; }
};

struct LogLine {
    std::array<char, kLineBytes> chars{};
    std::size_t size = 0;
};

struct State {
    std::mutex mutex; // install and uninstall; never taken by a crash
    std::atomic<bool> installed{false};
    std::atomic<bool> handling{false};
    Text folder;
    Text game;
    Text game_version;
    std::atomic<std::size_t> log_lines{32};
    std::array<LogLine, kMaxLines> lines;
    std::atomic<std::uint64_t> next_line{0};
};

State& state() {
    static State instance;
    return instance;
}

// Keeps a log line for the next report, then passes it on.
void remember(std::string_view line) {
    State& s = state();
    const std::uint64_t index = s.next_line.fetch_add(1);
    LogLine& slot = s.lines[index % kMaxLines];
    slot.size = std::min(line.size(), slot.chars.size());
    std::memcpy(slot.chars.data(), line.data(), slot.size);
}

// A report as it is built.
class Report {
public:
    void clear() { size_ = 0; }
    void put(std::string_view text) {
        const std::size_t n = std::min(text.size(), buffer_.size() - size_);
        std::memcpy(buffer_.data() + size_, text.data(), n);
        size_ += n;
    }
    void put(char c) {
        if (size_ < buffer_.size()) {
            buffer_[size_++] = c;
        }
    }
    void number(std::uint64_t value) {
        std::array<char, 24> digits{};
        std::size_t n = 0;
        do {
            digits[n++] = static_cast<char>('0' + (value % 10));
            value /= 10;
        } while (value != 0);
        while (n > 0) {
            put(digits[--n]);
        }
    }
    void two_digits(std::uint64_t value) {
        put(static_cast<char>('0' + ((value / 10) % 10)));
        put(static_cast<char>('0' + (value % 10)));
    }
    // A JSON string, quoted.
    void string(std::string_view text) {
        static constexpr std::string_view kHex = "0123456789abcdef";
        put('"');
        for (const char c : text) {
            const auto byte = static_cast<unsigned char>(c);
            if (c == '"' || c == '\\') {
                put('\\');
                put(c);
            } else if (byte < 0x20) {
                put("\\u00");
                put(kHex[byte >> 4U]);
                put(kHex[byte & 0xFU]);
            } else {
                put(c);
            }
        }
        put('"');
    }
    void key(std::string_view name) {
        string(name);
        put(':');
    }
    [[nodiscard]] std::string_view view() const { return {buffer_.data(), size_}; }

private:
    std::array<char, kReportBytes> buffer_{};
    std::size_t size_ = 0;
};

Report& report_buffer() {
    static Report instance;
    return instance;
}

// "2026-11-27T18:05:00Z", from days since 1970 by the civil calendar.
void put_time(Report& out, std::int64_t seconds) {
    const std::int64_t days = seconds >= 0 ? seconds / 86400 : ((seconds + 1) / 86400) - 1;
    const std::int64_t rest = seconds - (days * 86400);
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const std::int64_t doe = z - (era * 146097);
    const std::int64_t yoe = (doe - (doe / 1460) + (doe / 36524) - (doe / 146096)) / 365;
    const std::int64_t doy = doe - ((365 * yoe) + (yoe / 4) - (yoe / 100));
    const std::int64_t mp = ((5 * doy) + 2) / 153;
    const std::int64_t day = doy - (((153 * mp) + 2) / 5) + 1;
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t year = yoe + (era * 400) + (month <= 2 ? 1 : 0);
    out.put('"');
    out.number(static_cast<std::uint64_t>(year));
    out.put('-');
    out.two_digits(static_cast<std::uint64_t>(month));
    out.put('-');
    out.two_digits(static_cast<std::uint64_t>(day));
    out.put('T');
    out.two_digits(static_cast<std::uint64_t>(rest / 3600));
    out.put(':');
    out.two_digits(static_cast<std::uint64_t>((rest / 60) % 60));
    out.put(':');
    out.two_digits(static_cast<std::uint64_t>(rest % 60));
    out.put("Z\"");
}

constexpr std::string_view kArch =
#if defined(__x86_64__) || defined(_M_X64)
    "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    "arm64";
#elif defined(__arm__)
    "arm";
#elif defined(__i386__) || defined(_M_IX86)
    "x86";
#elif defined(__wasm__)
    "wasm";
#else
    "unknown";
#endif

// One frame of the stack: its address, and the module and exported symbol it is in.
struct Frame {
    std::uintptr_t address = 0; // where it runs: the fault's, else a return address less one
    std::uintptr_t offset = 0;  // from the module's start
    std::array<char, 512> module{};
    const char* symbol = nullptr;
};

std::array<Frame, kMaxFrames>& frames() {
    static std::array<Frame, kMaxFrames> instance;
    return instance;
}

#if defined(SLASH_CRASH_POSIX)

struct Unwind {
    std::array<std::uintptr_t, kMaxFrames> addresses{};
    std::size_t count = 0;
};

#if !defined(__APPLE__)
_Unwind_Reason_Code collect(_Unwind_Context* context, void* data) {
    auto* unwind = static_cast<Unwind*>(data);
    const auto ip = static_cast<std::uintptr_t>(_Unwind_GetIP(context));
    if (ip == 0 || unwind->count == unwind->addresses.size()) {
        return _URC_END_OF_STACK;
    }
    unwind->addresses[unwind->count++] = ip;
    return _URC_NO_REASON;
}
#endif

// The stack from the frame at start on (or the whole stack, when start isn't on it), each frame
// looked up in the modules loaded.
std::size_t capture(std::uintptr_t start) {
    static Unwind unwind;
    unwind.count = 0;
#if defined(__APPLE__)
    // Apple's _Unwind_Backtrace finds no frames here; backtrace() walks the frame pointers
    // Apple's ABIs keep, and takes no lock or memory.
    static std::array<void*, kMaxFrames> taken{};
    const int depth = backtrace(taken.data(), static_cast<int>(taken.size()));
    for (std::size_t i = 0; i < static_cast<std::size_t>(std::max(depth, 0)); ++i) {
        unwind.addresses[unwind.count++] = reinterpret_cast<std::uintptr_t>(taken[i]);
    }
#else
    _Unwind_Backtrace(collect, &unwind);
#endif
    std::size_t first = 0;
    if (start != 0) {
        for (std::size_t i = 0; i < unwind.count; ++i) {
            if (unwind.addresses[i] == start || unwind.addresses[i] == start + 1) {
                first = i;
                break;
            }
        }
    }
    std::size_t count = 0;
    for (std::size_t i = first; i < unwind.count; ++i) {
        Frame& frame = frames()[count++];
        // A return address points past its call; the call is a byte before.
        frame.address = i == first && start != 0 ? unwind.addresses[i] : unwind.addresses[i] - 1;
        frame.offset = frame.address;
        frame.module[0] = '\0';
        frame.symbol = nullptr;
        Dl_info info{};
        // NOLINTNEXTLINE(performance-no-int-to-ptr): an address from the stack, to look up
        if (dladdr(reinterpret_cast<void*>(frame.address), &info) != 0) {
            frame.offset = frame.address - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
            if (info.dli_fname != nullptr) {
                const std::size_t n =
                    std::min(std::strlen(info.dli_fname), frame.module.size() - 1);
                std::memcpy(frame.module.data(), info.dli_fname, n);
                frame.module[n] = '\0';
            }
            frame.symbol = info.dli_sname;
        }
    }
    return count;
}

#elif defined(SLASH_CRASH_WINDOWS)

std::size_t capture(std::uintptr_t start) {
    static std::array<void*, kMaxFrames> addresses{};
    const USHORT taken = RtlCaptureStackBackTrace(0, static_cast<DWORD>(addresses.size()),
                                                  addresses.data(), nullptr);
    std::size_t first = 0;
    if (start != 0) {
        for (USHORT i = 0; i < taken; ++i) {
            const auto at = reinterpret_cast<std::uintptr_t>(addresses[i]);
            if (at == start || at == start + 1) {
                first = i;
                break;
            }
        }
    }
    std::size_t count = 0;
    for (std::size_t i = first; i < taken; ++i) {
        Frame& frame = frames()[count++];
        const auto at = reinterpret_cast<std::uintptr_t>(addresses[i]);
        frame.address = i == first && start != 0 ? at : at - 1;
        frame.offset = frame.address;
        frame.module[0] = '\0';
        frame.symbol = nullptr;
        HMODULE module = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(frame.address), &module) != 0) {
            frame.offset = frame.address - reinterpret_cast<std::uintptr_t>(module);
            const DWORD n = GetModuleFileNameA(module, frame.module.data(),
                                               static_cast<DWORD>(frame.module.size()));
            frame.module[std::min<std::size_t>(n, frame.module.size() - 1)] = '\0';
        }
    }
    return count;
}

#else

std::size_t capture(std::uintptr_t /*start*/) {
    return 0;
}

#endif

// Makes each folder on the way to a report.
void make_folders(const char* path) {
#if defined(SLASH_CRASH_POSIX) || defined(SLASH_CRASH_WINDOWS)
    std::array<char, kTextBytes + 1> partial{};
    for (std::size_t i = 0; path[i] != '\0' && i < kTextBytes; ++i) {
        partial[i] = path[i];
        if ((path[i] == '/' || path[i] == '\\') && i > 0) {
            partial[i + 1] = '\0';
#if defined(SLASH_CRASH_WINDOWS)
            CreateDirectoryA(partial.data(), nullptr);
#else
            mkdir(partial.data(), 0755);
#endif
        }
    }
#else
    (void)path;
#endif
}

std::uint64_t process_id() {
#if defined(SLASH_CRASH_WINDOWS)
    return GetCurrentProcessId();
#elif defined(SLASH_CRASH_POSIX)
    return static_cast<std::uint64_t>(getpid());
#else
    return 0;
#endif
}

// Writes the report for a crash of reason whose stack starts at start, into the folder; its path
// goes in path (a buffer of kTextBytes + 64). False when it couldn't be written.
bool write_report(std::string_view reason, std::uintptr_t start,
                  std::array<char, kTextBytes + 64>& path) {
    State& s = state();
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    // crash-<time>-<process>.crash.json in the folder.
    Report& name = report_buffer();
    name.clear();
    name.put(s.folder.view());
    name.put("crash-");
    name.number(static_cast<std::uint64_t>(now));
    name.put('-');
    name.number(process_id());
    name.put(".crash.json");
    const std::string_view name_view = name.view();
    const std::size_t path_size = std::min(name_view.size(), path.size() - 1);
    std::memcpy(path.data(), name_view.data(), path_size);
    path[path_size] = '\0';

    const std::size_t count = capture(start);
    Report& out = report_buffer();
    out.clear();
    out.put('{');
    out.key("format");
    out.number(static_cast<std::uint64_t>(kCrashFormat));
    out.put(',');
    out.key("reason");
    out.string(reason);
    out.put(',');
    out.key("time");
    put_time(out, now);
    out.put(',');
    out.key("game");
    out.string(s.game.view());
    out.put(',');
    out.key("game_version");
    out.string(s.game_version.view());
    out.put(',');
    out.key("engine");
    out.string(version());
    out.put(',');
    out.key("platform");
    out.string(os_name());
    out.put(',');
    out.key("arch");
    out.string(kArch);
    out.put(',');
    out.key("frames");
    out.put('[');
    for (std::size_t i = 0; i < count; ++i) {
        const Frame& frame = frames()[i];
        if (i > 0) {
            out.put(',');
        }
        out.put('{');
        out.key("module");
        out.string(frame.module.data());
        out.put(',');
        out.key("offset");
        out.number(frame.offset);
        if (frame.symbol != nullptr) {
            out.put(',');
            out.key("symbol");
            out.string(frame.symbol);
        }
        out.put('}');
    }
    out.put("],");
    out.key("log");
    out.put('[');
    const std::uint64_t next = s.next_line.load();
    const auto kept =
        std::min<std::uint64_t>({next, s.log_lines.load(), static_cast<std::uint64_t>(kMaxLines)});
    for (std::uint64_t i = next - kept; i < next; ++i) {
        const LogLine& line = s.lines[i % kMaxLines];
        if (i > next - kept) {
            out.put(',');
        }
        out.string({line.chars.data(), line.size});
    }
    out.put("]}\n");

    make_folders(path.data());
    const std::string_view text = out.view();
#if defined(SLASH_CRASH_WINDOWS)
    HANDLE file = CreateFileA(path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok =
        WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(file);
    return ok != 0 && written == text.size();
#elif defined(SLASH_CRASH_POSIX)
    const int file = open(path.data(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0) {
        return false;
    }
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = write(file, text.data() + done, text.size() - done);
        if (n <= 0) {
            break;
        }
        done += static_cast<std::size_t>(n);
    }
    close(file);
    return done == text.size();
#else
    (void)text;
    return false;
#endif
}

#if defined(SLASH_CRASH_POSIX) || defined(SLASH_CRASH_WINDOWS)

std::string_view signal_name(int signal) {
    switch (signal) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGABRT:
        return "SIGABRT";
    case SIGFPE:
        return "SIGFPE";
    case SIGILL:
        return "SIGILL";
#if defined(SLASH_CRASH_POSIX)
    case SIGBUS:
        return "SIGBUS";
    case SIGTRAP:
        return "SIGTRAP";
#endif
    default:
        return "signal";
    }
}

#endif

#if defined(SLASH_CRASH_POSIX)

constexpr std::array<int, 6> kSignals{SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS, SIGTRAP};

struct Handlers {
    std::array<struct sigaction, kSignals.size()> previous{};
    bool set = false;
    std::array<char, 65536> stack{};
};

Handlers& handlers() {
    static Handlers instance;
    return instance;
}

// Where the signal's thread was: the faulting instruction.
std::uintptr_t fault_address(void* context) {
    if (context == nullptr) {
        return 0;
    }
    const auto* uc = static_cast<const ucontext_t*>(context);
#if defined(__APPLE__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(uc->uc_mcontext->__ss.__rip);
#elif defined(__APPLE__) && defined(__aarch64__)
    return static_cast<std::uintptr_t>(__darwin_arm_thread_state64_get_pc(uc->uc_mcontext->__ss));
#elif defined(__linux__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
#elif defined(__linux__) && defined(__i386__)
    return static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_EIP]);
#elif defined(__linux__) && defined(__aarch64__)
    return static_cast<std::uintptr_t>(uc->uc_mcontext.pc);
#elif defined(__linux__) && defined(__arm__)
    return static_cast<std::uintptr_t>(uc->uc_mcontext.arm_pc);
#else
    (void)uc;
    return 0;
#endif
}

void on_signal(int signal, siginfo_t* info, void* context) {
    State& s = state();
    if (s.installed.load() && !s.handling.exchange(true)) {
        std::array<char, kTextBytes + 64> path{};
        write_report(signal_name(signal), fault_address(context), path);
    }
    // The handler that was there before takes it from here: a fault happens again as the
    // instruction reruns, and a raised signal is raised again.
    Handlers& h = handlers();
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        if (kSignals[i] == signal) {
            sigaction(signal, &h.previous[i], nullptr);
        }
    }
    if (info == nullptr || info->si_code <= 0 || signal == SIGABRT) {
        raise(signal);
    }
}

void set_handlers() {
    Handlers& h = handlers();
    if (h.set) {
        return;
    }
    h.set = true;
    stack_t stack{};
    stack.ss_sp = h.stack.data();
    stack.ss_size = h.stack.size();
    sigaltstack(&stack, nullptr);
    struct sigaction action {};
    action.sa_sigaction = on_signal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        sigaction(kSignals[i], &action, &h.previous[i]);
    }
}

void clear_handlers() {
    Handlers& h = handlers();
    if (!h.set) {
        return;
    }
    h.set = false;
    for (std::size_t i = 0; i < kSignals.size(); ++i) {
        sigaction(kSignals[i], &h.previous[i], nullptr);
    }
}

#elif defined(SLASH_CRASH_WINDOWS)

std::string_view exception_name(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
        return "EXCEPTION_ACCESS_VIOLATION";
    case EXCEPTION_STACK_OVERFLOW:
        return "EXCEPTION_STACK_OVERFLOW";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
        return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case EXCEPTION_ILLEGAL_INSTRUCTION:
        return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case EXCEPTION_IN_PAGE_ERROR:
        return "EXCEPTION_IN_PAGE_ERROR";
    default:
        return "EXCEPTION";
    }
}

struct Handlers {
    LPTOP_LEVEL_EXCEPTION_FILTER previous = nullptr;
    void (*previous_abort)(int) = SIG_DFL;
    bool set = false;
};

Handlers& handlers() {
    static Handlers instance;
    return instance;
}

LONG WINAPI on_exception(EXCEPTION_POINTERS* pointers) {
    State& s = state();
    if (s.installed.load() && !s.handling.exchange(true)) {
        std::array<char, kTextBytes + 64> path{};
        const DWORD code = pointers->ExceptionRecord->ExceptionCode;
        write_report(exception_name(code),
                     reinterpret_cast<std::uintptr_t>(pointers->ExceptionRecord->ExceptionAddress),
                     path);
    }
    const LPTOP_LEVEL_EXCEPTION_FILTER previous = handlers().previous;
    return previous != nullptr ? previous(pointers) : EXCEPTION_CONTINUE_SEARCH;
}

void on_abort(int signal) {
    State& s = state();
    if (s.installed.load() && !s.handling.exchange(true)) {
        std::array<char, kTextBytes + 64> path{};
        write_report(signal_name(signal), 0, path);
    }
    std::signal(SIGABRT, handlers().previous_abort);
    std::raise(SIGABRT);
}

void set_handlers() {
    Handlers& h = handlers();
    if (h.set) {
        return;
    }
    h.set = true;
    h.previous = SetUnhandledExceptionFilter(on_exception);
    h.previous_abort = std::signal(SIGABRT, on_abort);
}

void clear_handlers() {
    Handlers& h = handlers();
    if (!h.set) {
        return;
    }
    h.set = false;
    SetUnhandledExceptionFilter(h.previous);
    std::signal(SIGABRT, h.previous_abort);
}

#else

void set_handlers() {}
void clear_handlers() {}

#endif

std::string with_separator(std::string folder) {
    if (!folder.empty() && folder.back() != '/' && folder.back() != '\\') {
        folder += '/';
    }
    return folder;
}

} // namespace

void install_crash_handler(CrashSettings settings) {
    State& s = state();
    const std::scoped_lock lock(s.mutex);
    s.folder.set(with_separator(std::move(settings.folder)));
    s.game.set(settings.game);
    s.game_version.set(settings.game_version);
    s.log_lines = std::min(settings.log_lines, kMaxLines);
    log::set_tap(remember);
    s.handling = false;
    s.installed = true;
    set_handlers();
}

void uninstall_crash_handler() {
    State& s = state();
    const std::scoped_lock lock(s.mutex);
    s.installed = false;
    log::set_tap(nullptr);
    clear_handlers();
}

bool crash_handler_installed() {
    return state().installed.load();
}

#if defined(__GNUC__) || defined(__clang__)
[[gnu::noinline]]
#endif
Result<std::string> write_crash_report(std::string_view reason) {
    State& s = state();
    const std::scoped_lock lock(s.mutex);
    if (!s.installed.load()) {
        return make_error(ErrorCode::InvalidArgument, "crash reports aren't on: call "
                                                      "install_crash_handler first");
    }
    std::uintptr_t caller = 0;
#if defined(__GNUC__) || defined(__clang__)
    caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
#endif
    std::array<char, kTextBytes + 64> path{};
    if (!write_report(reason, caller, path)) {
        return make_error(ErrorCode::PlatformFailure,
                          "the crash report could not be written: " + std::string(path.data()));
    }
    return std::string(path.data());
}

std::string user_crash_folder(std::string_view game_name) {
    const std::string name(game_name);
    char* found = SDL_GetPrefPath("", name.c_str());
    if (found == nullptr) {
        return {};
    }
    std::string out = std::string(found) + "crashes/";
    SDL_free(found);
    return out;
}

std::string project_crash_folder(std::string_view project_folder) {
    return with_separator(std::string(project_folder)) + ".slash/crashes/";
}

} // namespace slash::platform
