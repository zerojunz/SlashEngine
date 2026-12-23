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

#ifndef __EMSCRIPTEN__
namespace {

[[maybe_unused]] const bool kSlashHomeSet = [] {
    if (slash::platform::environment_variable("SLASH_HOME").empty()) {
        const std::string folder = (std::filesystem::current_path() / "slash-home").string();
        SDL_setenv_unsafe("SLASH_HOME", folder.c_str(), 1);
    }
    return true;
}();

[[maybe_unused]] const bool kShaderCompilerInstalled = [] {
    slash::shader_compiler::install();
    return true;
}();

constexpr auto kTestCaseLimit = std::chrono::minutes(8);
constexpr int kStuckExitCode = 75;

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

    static void print_stacks() {
#ifdef __APPLE__
        const std::string file = "/tmp/slash-stuck-" + std::to_string(getpid()) + ".txt";
        const std::string sample =
            "/usr/bin/sample " + std::to_string(getpid()) + " 1 -file " + file;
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

}
#else
int main(int argc, char** argv) {
    doctest::Context context(argc, argv);
    const int result = context.run();
    std::puts("SLASH_WEB_TESTS_COMPLETE");
    std::fflush(stdout);
    std::exit(result);
}
#endif
