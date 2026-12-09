// A stand-in for "slash-cli edit", for the editor.open and Scenes tab tests: appends its
// arguments, one line, to the file FAKE_EDITOR_LOG names, then waits as an editor window would,
// until that file is deleted (or 60 seconds pass).

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {

std::string environment(const char* name) {
#if defined(_MSC_VER)
    // MSVC deprecates getenv.
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): one thread
    return value == nullptr ? std::string() : std::string(value);
#endif
}

} // namespace

int main(int argc, char** argv) {
    const std::string log = environment("FAKE_EDITOR_LOG");
    if (log.empty()) {
        return 0;
    }
    {
        std::string line;
        for (int i = 1; i < argc; ++i) {
            line += (i > 1 ? " " : "") + std::string(argv[i]); // NOLINT(*-pointer-arithmetic)
        }
        std::ofstream(log, std::ios::app) << line << "\n";
    }
    constexpr int kTenths = 600;
    for (int i = 0; i < kTenths && std::filesystem::exists(log); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return 0;
}
