#pragma once

// Helpers shared by the exporter's sources. Not installed or used outside tools/exporter.

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/process.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::exporter::detail {

// How many ticks an exported game runs in its headless test.
inline constexpr std::uint64_t kTestTicks = 60;

// What went wrong in an export. Each step fills one in and returns false.
struct Failure {
    std::string step;
    std::string message;
    json::Value details; // merged into the error object
};

// A path with '/' separators, for results and messages.
[[nodiscard]] std::string display(const std::filesystem::path& path);

// The absolute, normalized form of path.
[[nodiscard]] std::string absolute_text(const std::filesystem::path& path);

// The value of an environment variable, or "" if it is not set.
[[nodiscard]] std::string environment(std::string_view name);

// The folder named by an environment variable, else ~/.slash/<folder>.
[[nodiscard]] std::filesystem::path slash_home_dir(std::string_view override_variable,
                                                   std::string_view folder);

// Whether `program --version` runs and succeeds.
[[nodiscard]] bool program_runs(const std::string& program);

// A program on PATH (with ".exe" on Windows), or "" if there is none.
[[nodiscard]] std::string find_on_path(std::string_view name);

// Runs one build step, appending its output to the log. On failure, records the step with the
// end of its output.
bool step(const std::string& name, const std::vector<std::string>& args,
          const platform::ProcessOptions& process, Failure& failure);

// Signs each library and framework in a bundle's Frameworks folder with args (codesign and its
// options) followed by its path, as Apple wants nested code signed before the bundle around it.
// Does nothing if there is no such folder.
bool sign_nested(const std::filesystem::path& frameworks, const std::vector<std::string>& args,
                 const platform::ProcessOptions& process, Failure& failure);

// The distinct install names in `otool -D` output, in order, skipping header lines ending in ':'.
[[nodiscard]] std::vector<std::string> parse_install_names(std::string_view otool_output);

// The Mach-O binary inside a .dylib file or .framework bundle in Frameworks, if one exists.
[[nodiscard]] std::optional<std::filesystem::path>
framework_binary(const std::filesystem::path& entry);

// Whether an XCFramework Info.plist library entry satisfies the architecture required for platform
// and arch. Returns true when SupportedArchitectures is absent so minimal plists still match.
[[nodiscard]] bool xcframework_matches_arch(const json::Value& library, std::string_view platform,
                                            std::string_view arch);

// The finished game's summary line in the output of `<game> --headless --ticks n`.
[[nodiscard]] std::optional<json::Value> find_summary(const std::string& output);

// Copies what an export's test reports from the game's summary into test: its ticks, entities,
// the services' backends, if it ran on any, and the plugins it loaded.
void add_summary(json::Value& test, const json::Value& summary);

// The total size of the files in a folder.
[[nodiscard]] std::uint64_t folder_bytes(const std::filesystem::path& folder);

// Folders an export must never ship: hidden ones (.git, .slash), build output and game sources.
[[nodiscard]] bool skipped_folder(const std::filesystem::path& name);

// The last lines of a failed tool's output, or its error message if it did not run.
[[nodiscard]] inline std::string tail_of(const Result<platform::ProcessResult>& result) {
    if (!result) {
        return result.error().message;
    }
    std::string tail = result.value().tail;
    while (!tail.empty() && (tail.back() == '\n' || tail.back() == '\r')) {
        tail.pop_back();
    }
    return tail;
}

// A string without the newlines, carriage returns and spaces at its end.
[[nodiscard]] inline std::string trimmed(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

// A JSON Schema object with no extra properties allowed.
[[nodiscard]] inline json::Value object_schema(json::Object properties,
                                               std::string_view description) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["description"] = description;
    schema["properties"] = std::move(properties);
    return schema;
}

} // namespace slash::exporter::detail
