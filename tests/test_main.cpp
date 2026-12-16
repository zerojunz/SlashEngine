#ifdef __EMSCRIPTEN__
#define DOCTEST_CONFIG_IMPLEMENT
#else
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "slash/platform/process.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"

#include <SDL3/SDL_stdinc.h>

#include <filesystem>
#endif

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#ifdef __APPLE__
#include <unistd.h>
#endif

// The web build (tests/web) has only the drawing tests, and no threads.
#ifndef __EMSCRIPTEN__
namespace {

// Tests never touch the person's own ~/.slash (the machine's history ID): SLASH_HOME, which ctest
// sets too, defaults to a folder where the tests run.
[[maybe_unused]] const bool kSlashHomeSet = [] {
    if (slash::platform::environment_variable("SLASH_HOME").empty()) {
        const std::string folder = (std::filesystem::current_path() / "slash-home").string();
        SDL_setenv_unsafe("SLASH_HOME", folder.c_str(), 1);
    }
    return true;
}();

// The tests compile a game's shaders, as the tools do.
[[maybe_unused]] const bool kShaderCompilerInstalled = [] {
    slash::shader_compiler::install();
    return true;
}();

// A test case that runs this long is stuck. The watchdog names it and ends the run, so CI fails
// with the culprit instead of waiting for the job's time limit. The first case in a run to use
// Metal compiles its shaders cold, which takes a slow macOS runner over five minutes for the 3D
// particle shader (300 KB of MSL); stopping it mid-compile leaves Metal's cache cold for the
// retry, which then stops in the same place. Eight stays under ctest's ten. It exits with
// kStuckExitCode, on which tests/retry_stuck.cmake runs the shard once more: a GPU driver that
// hangs now and then doesn't fail the run, one that hangs every time still does.
constexpr auto kTestCaseLimit = std::chrono::minutes(8);
constexpr int kStuckExitCode = 75; // EX_TEMPFAIL

class Watchdog : public doctest::IReporter {
public:
    explicit Watchdog(const doctest::ContextOptions& /*options*/) {}

    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;
    Watchdog(Watchdog&&) = delete;
    Watchdog& operator=(Watchdog&&) = delete;

    ~Watchdog() override {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void test_run_start() override {
        thread_ = std::thread([this] { watch(); });
    }

    void test_case_start(const doctest::TestCaseData& data) override {
        {
            const std::lock_guard lock(mutex_);
            name_ = data.m_name;
            file_ = data.m_file.c_str();
            started_ = std::chrono::steady_clock::now();
            running_ = true;
        }
        changed_.notify_all();
    }

    void test_case_end(const doctest::CurrentTestCaseStats& /*stats*/) override {
        const std::lock_guard lock(mutex_);
        running_ = false;
        note_time(std::chrono::steady_clock::now() - started_);
    }

    // ctest prints a stuck run's output only if it reached the pipe.
    void test_run_end(const doctest::TestRunStats& /*stats*/) override { std::fflush(stdout); }

    void report_query(const doctest::QueryData& /*data*/) override {}
    void test_case_reenter(const doctest::TestCaseData& /*data*/) override {}
    void test_case_exception(const doctest::TestCaseException& /*exception*/) override {}
    void subcase_start(const doctest::SubcaseSignature& /*signature*/) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData& /*data*/) override {}
    void log_message(const doctest::MessageData& /*data*/) override {}
    void test_case_skipped(const doctest::TestCaseData& /*data*/) override {}

private:
    // A test case that took kSlowTestCase or longer goes on a line of SLASH_TEST_TIMES' file, when
    // it is set (tests/retry_stuck.cmake sets it per shard), so CI can show where a slow shard's
    // time went though ctest shows only a failed test's output.
    void note_time(std::chrono::steady_clock::duration took) const {
        constexpr auto kSlowTestCase = std::chrono::seconds(5);
        if (took < kSlowTestCase) {
            return;
        }
        const std::string path = slash::platform::environment_variable("SLASH_TEST_TIMES");
        if (path.empty()) {
            return;
        }
        std::ofstream file(path, std::ios::app);
        std::array<char, 32> seconds{};
        std::snprintf(seconds.data(), seconds.size(), "%7.1f s  ",
                      std::chrono::duration<double>(took).count());
        file << seconds.data() << name_ << " (" << file_ << ")\n";
    }

    // Every thread's stack, so that a stuck case shows where it waits: on macOS from sample,
    // which comes with the system, into the run's output. Elsewhere nothing.
    static void print_stacks() {
#ifdef __APPLE__
        const std::string file = "/tmp/slash-stuck-" + std::to_string(getpid()) + ".txt";
        const std::string sample =
            "/usr/bin/sample " + std::to_string(getpid()) + " 1 -file " + file;
        // CI's runners let sudo run without a password, should sample need it.
        const std::string command =
            "(" + sample + " || sudo -n " + sample + ") >/dev/null 2>&1 && cat " + file + " >&2";
        const int printed = std::system(command.c_str());
        if (printed != 0) {
            std::fprintf(stderr, "sample couldn't print the stacks (%d)\n", printed);
        }
        std::fflush(stderr);
#endif
    }

    void watch() {
        std::unique_lock lock(mutex_);
        while (!stopping_) {
            if (!running_) {
                changed_.wait(lock);
                continue;
            }
            const auto started = started_;
            const auto deadline = started + kTestCaseLimit;
            if (changed_.wait_until(lock, deadline) == std::cv_status::timeout && running_ &&
                started_ == started && std::chrono::steady_clock::now() >= deadline) {
                std::fprintf(stderr, "test case \"%s\" (%s) ran for over %lld s; stopping\n",
                             name_.c_str(), file_.c_str(),
                             static_cast<long long>(std::chrono::seconds(kTestCaseLimit).count()));
                std::fflush(stderr);
                print_stacks();
                std::_Exit(kStuckExitCode);
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::thread thread_;
    std::string name_;
    std::string file_;
    std::chrono::steady_clock::time_point started_;
    bool running_ = false;
    bool stopping_ = false;
};

REGISTER_LISTENER("watchdog", 1, Watchdog);

} // namespace
#else
// Waiting for the GPU unwinds main with Asyncify, which loses what it returns, so the web build
// exits with the tests' result itself.
int main(int argc, char** argv) {
    doctest::Context context(argc, argv);
    std::exit(context.run());
}
#endif
