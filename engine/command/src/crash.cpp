// crash.analyze: groups the crash reports games write (slash/platform/crash.hpp) by their cause,
// the reason and the top of the stack, and names the likely cause in the game's code: the first
// frame whose function the game's sources (project.json's gameplay.sources) define, found by
// reading them (outline_cpp), or the file and line a symbolizer reads from the build's debug
// information.
#include "slash/command/crash.hpp"

#include "slash/command/cpp_outline.hpp"
#include "slash/command/session.hpp"
#include "slash/platform/crash.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__has_include)
#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#define SLASH_HAS_CXXABI 1
#endif
#endif

namespace slash::command {
namespace {

constexpr std::size_t kGroupFrames = 3; // frames that decide a group, after the reason
constexpr std::size_t kShownFrames = 8; // frames each group lists
constexpr std::size_t kShownLog = 5;    // log lines each group lists, from its newest report
constexpr std::size_t kShownFiles = 5;  // report files each group names
constexpr std::int64_t kDefaultLimit = 10;

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
    return schema;
}

json::Value params_schema(json::Object properties) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = std::move(properties);
    return schema;
}

// A file's name without its folders.
std::string_view base_name(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// The qualified name in a mangled one, without its parameters: "_ZN4cave3Bat6updateEf" is
// "cave::Bat::update". For a C++ library that can't demangle (MSVC's, reading a report from
// another platform); nested names and plain ones only, else "".
std::string qualified_name(std::string_view symbol) {
    while (symbol.starts_with("__Z")) {
        symbol.remove_prefix(1); // Apple's extra underscore
    }
    if (!symbol.starts_with("_Z")) {
        return {};
    }
    symbol.remove_prefix(2);
    const bool nested = symbol.starts_with('N');
    if (nested) {
        symbol.remove_prefix(1);
        while (!symbol.empty() &&
               (symbol.front() == 'K' || symbol.front() == 'V' || symbol.front() == 'r')) {
            symbol.remove_prefix(1); // a member function's const, volatile, restrict
        }
    }
    std::string out;
    while (!symbol.empty() && symbol.front() >= '0' && symbol.front() <= '9') {
        std::size_t length = 0;
        while (!symbol.empty() && symbol.front() >= '0' && symbol.front() <= '9') {
            length = (length * 10) + static_cast<std::size_t>(symbol.front() - '0');
            symbol.remove_prefix(1);
        }
        if (length == 0 || length > symbol.size()) {
            return {};
        }
        if (!out.empty()) {
            out += "::";
        }
        out += symbol.substr(0, length);
        symbol.remove_prefix(length);
        if (!nested) {
            break;
        }
    }
    if (nested && !symbol.starts_with('E')) {
        return {};
    }
    return out;
}

// A C++ symbol as written in source; mangled names are demangled where the C++ library can,
// else named without their parameters.
std::string demangle(const std::string& symbol) {
#if defined(SLASH_HAS_CXXABI)
    int status = 0;
    char* out = abi::__cxa_demangle(symbol.c_str(), nullptr, nullptr, &status);
    if (status == 0 && out != nullptr) {
        std::string text(out);
        std::free(out); // NOLINT(cppcoreguidelines-no-malloc): __cxa_demangle allocates with malloc
        return text;
    }
    std::free(out); // NOLINT(cppcoreguidelines-no-malloc)
#endif
    const std::string name = qualified_name(symbol);
    return name.empty() ? symbol : name;
}

// Without template arguments: "a::B<int>::f" is "a::B::f".
std::string without_templates(std::string_view text) {
    std::string out;
    int depth = 0;
    for (const char c : text) {
        if (c == '<') {
            ++depth;
        } else if (c == '>') {
            depth = std::max(0, depth - 1);
        } else if (depth == 0) {
            out += c;
        }
    }
    return out;
}

// The function a demangled name is in, qualified, without parameters, return type or template
// arguments: "void game::Enemy<int>::update(float) const" is "game::Enemy::update", and a
// lambda's is the function it is written in.
std::string function_name(std::string_view demangled) {
    std::string text(demangled);
    constexpr std::string_view kAnonymous = "(anonymous namespace)::";
    for (std::size_t at = text.find(kAnonymous); at != std::string::npos;
         at = text.find(kAnonymous)) {
        text.erase(at, kAnonymous.size());
    }
    text = without_templates(text);
    if (const std::size_t open = text.find('('); open != std::string::npos) {
        text.resize(open);
    }
    if (const std::size_t space = text.find_last_of(' '); space != std::string::npos) {
        text.erase(0, space + 1);
    }
    return text;
}

// One function the game's sources define.
struct Definition {
    std::string qualified; // "game::Enemy::update"
    std::string file;
    int line = 0;
};

// Whether a function named qualified (from a stack) is this definition: the same name, or one
// is the other with namespaces in front.
bool same_function(std::string_view qualified, std::string_view defined) {
    if (qualified.empty() || defined.empty()) {
        return false;
    }
    const auto ends_with_part = [](std::string_view longer, std::string_view shorter) {
        return longer.size() > shorter.size() + 2 && longer.ends_with(shorter) &&
               longer.substr(longer.size() - shorter.size() - 2, 2) == "::";
    };
    return qualified == defined || ends_with_part(qualified, defined) ||
           ends_with_part(defined, qualified);
}

bool inside(std::string_view path, std::string_view folder) {
    while (folder.ends_with('/')) {
        folder.remove_suffix(1);
    }
    if (folder.empty() || folder == ".") {
        return true;
    }
    return path == folder ||
           (path.starts_with(folder) && path.size() > folder.size() && path[folder.size()] == '/');
}

bool source_file(std::string_view path) {
    constexpr std::array<std::string_view, 5> kSuffixes = {".cpp", ".cc", ".cxx", ".hpp", ".h"};
    return std::ranges::any_of(kSuffixes,
                               [&](std::string_view suffix) { return path.ends_with(suffix); });
}

// Every function the game's sources define.
std::vector<Definition> game_functions(Session& session, std::vector<std::string>& files) {
    std::vector<Definition> out;
    auto project = session.read_project_file("project.json");
    if (!project) {
        return out;
    }
    const std::optional<std::string>& project_text = project.value();
    if (!project_text) {
        return out;
    }
    auto parsed = json::parse(*project_text);
    if (!parsed || !parsed.value().is_object()) {
        return out;
    }
    const json::Value* gameplay = parsed.value().find("gameplay");
    const json::Value* sources =
        gameplay != nullptr && gameplay->is_object() ? gameplay->find("sources") : nullptr;
    if (sources == nullptr || !sources->is_array()) {
        return out;
    }
    auto listed = platform::list_files(session.options().project_root, [](std::string_view folder) {
        return folder != "build/" && folder != ".slash/" && folder != ".git/";
    });
    if (!listed) {
        return out;
    }
    for (const std::string& file : listed.value()) {
        const bool in_sources =
            std::ranges::any_of(sources->as_array(), [&](const json::Value& root) {
                return root.is_string() && inside(file, root.as_string());
            });
        if (!in_sources || !source_file(file)) {
            continue;
        }
        files.push_back(file);
        auto text = session.read_project_file(file);
        if (!text) {
            continue;
        }
        const std::optional<std::string>& contents = text.value();
        if (!contents) {
            continue;
        }
        for (const CppSymbol& symbol : outline_cpp(*contents).symbols) {
            if (symbol.kind != "function" || !symbol.definition) {
                continue;
            }
            const std::string name = without_templates(symbol.name);
            std::string qualified = without_templates(symbol.scope);
            if (qualified.empty() || name.starts_with(qualified + "::")) {
                qualified = name;
            } else {
                qualified += "::";
                qualified += name;
            }
            out.push_back({.qualified = std::move(qualified), .file = file, .line = symbol.line});
        }
    }
    return out;
}

// One frame of a report.
struct Frame {
    std::string module; // the file's name, without folders
    std::uint64_t offset = 0;
    std::string symbol;   // as the report gives it, mangled
    std::string function; // demangled, or what the symbolizer named
    std::string source;   // "src/enemy.cpp:42" from debug information, or ""
};

struct Report {
    std::string file;
    std::string reason;
    std::string time;
    std::string game_version;
    std::string platform;
    std::vector<Frame> frames;
    std::vector<std::string> log;
};

std::string string_member(const json::Value& value, std::string_view key) {
    const json::Value* found = value.find(key);
    return found != nullptr && found->is_string() ? found->as_string() : std::string();
}

std::optional<Report> read_report(const std::string& name, const std::string& text) {
    auto parsed = json::parse(text);
    if (!parsed || !parsed.value().is_object()) {
        return std::nullopt;
    }
    const json::Value& value = parsed.value();
    const json::Value* format = value.find("format");
    const json::Value* frames = value.find("frames");
    if (format == nullptr || !format->is_int() || format->as_int() > platform::kCrashFormat ||
        frames == nullptr || !frames->is_array()) {
        return std::nullopt;
    }
    Report report;
    report.file = name;
    report.reason = string_member(value, "reason");
    report.time = string_member(value, "time");
    report.game_version = string_member(value, "game_version");
    report.platform = string_member(value, "platform");
    for (const json::Value& item : frames->as_array()) {
        if (!item.is_object()) {
            continue;
        }
        Frame frame;
        frame.module = base_name(string_member(item, "module"));
        frame.symbol = string_member(item, "symbol");
        if (const json::Value* offset = item.find("offset");
            offset != nullptr && offset->is_int()) {
            frame.offset = static_cast<std::uint64_t>(offset->as_int());
        }
        if (!frame.symbol.empty()) {
            frame.function = demangle(frame.symbol);
        }
        report.frames.push_back(std::move(frame));
    }
    if (const json::Value* log = value.find("log"); log != nullptr && log->is_array()) {
        for (const json::Value& line : log->as_array()) {
            if (line.is_string()) {
                report.log.push_back(line.as_string());
            }
        }
    }
    return report;
}

// Where a binary expects to be loaded: the lowest address its code is linked at, which a report's
// offsets (from where the module was loaded) are added to. ELF, 64-bit Mach-O and PE files; 0
// for others.
std::uint64_t link_base(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb"); // NOLINT(cppcoreguidelines-owning-memory)
    if (file == nullptr) {
        return 0;
    }
    std::vector<unsigned char> head(std::size_t{64} * 1024);
    head.resize(std::fread(head.data(), 1, head.size(), file));
    std::fclose(file); // NOLINT(cppcoreguidelines-owning-memory)
    const auto read = [&](std::size_t at, std::size_t bytes) -> std::uint64_t {
        if (at + bytes > head.size()) {
            return 0;
        }
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < bytes; ++i) {
            value |= static_cast<std::uint64_t>(head[at + i]) << (8 * i); // little-endian
        }
        return value;
    };
    if (head.size() >= 64 && head[0] == 0x7f && head[1] == 'E' && head[2] == 'L' &&
        head[3] == 'F') {
        const bool wide = head[4] == 2;
        const std::uint64_t phoff = wide ? read(32, 8) : read(28, 4);
        const std::uint64_t phentsize = read(wide ? 54 : 42, 2);
        const std::uint64_t phnum = read(wide ? 56 : 44, 2);
        std::uint64_t lowest = ~std::uint64_t{0};
        for (std::uint64_t i = 0; i < phnum; ++i) {
            const std::size_t at = phoff + (i * phentsize);
            if (read(at, 4) == 1) { // PT_LOAD
                lowest = std::min(lowest, wide ? read(at + 16, 8) : read(at + 8, 4));
            }
        }
        return lowest == ~std::uint64_t{0} ? 0 : lowest & ~std::uint64_t{0xfff};
    }
    if (read(0, 4) == 0xfeedfacf) { // 64-bit Mach-O: __TEXT's address
        const std::uint64_t commands = read(16, 4);
        std::size_t at = 32;
        for (std::uint64_t i = 0; i < commands && at + 8 <= head.size(); ++i) {
            const std::uint64_t command = read(at, 4);
            const std::uint64_t size = read(at + 4, 4);
            if (command == 0x19 && std::memcmp(head.data() + at + 8, "__TEXT", 7) == 0) {
                return read(at + 24, 8);
            }
            if (size == 0) {
                break;
            }
            at += size;
        }
        return 0;
    }
    if (head.size() >= 64 && head[0] == 'M' && head[1] == 'Z') { // PE: the image base
        const std::uint64_t pe = read(0x3c, 4);
        if (read(pe, 4) == 0x4550) {
            const std::uint64_t optional = pe + 24;
            const std::uint64_t magic = read(optional, 2);
            return magic == 0x20b ? read(optional + 24, 8) : read(optional + 28, 4);
        }
    }
    return 0;
}

std::string hex(std::uint64_t value) {
    std::array<char, 24> text{};
    const int n =
        std::snprintf(text.data(), text.size(), "0x%llx", static_cast<unsigned long long>(value));
    return {text.data(), static_cast<std::size_t>(std::max(n, 0))};
}

// A path the symbolizer printed, as a project path where it is one of the game's sources.
std::string project_path(std::string_view printed, const std::vector<std::string>& sources) {
    std::string path(printed);
    std::ranges::replace(path, '\\', '/');
    for (const std::string& source : sources) {
        if (path == source || (path.ends_with(source) && path.size() > source.size() &&
                               path[path.size() - source.size() - 1] == '/')) {
            return source;
        }
    }
    return path;
}

// Names the frames in binary (a project path) with a symbolizer that reads its debug information:
// llvm-symbolizer, else llvm-addr2line or addr2line. Returns which ran, or an error.
Result<std::string> symbolize(Session& session, std::string_view binary,
                              std::vector<Report>& reports,
                              const std::vector<std::string>& sources) {
    auto full = session.resolve_path(binary);
    if (!full) {
        return full.error();
    }
    if (!platform::file_stamp(full.value())) {
        return make_error(ErrorCode::NotFound, "no file " + std::string(binary));
    }
    const std::string module(base_name(binary));
    const std::uint64_t base = link_base(full.value());
    std::vector<Frame*> wanted;
    for (Report& report : reports) {
        for (Frame& frame : report.frames) {
            if (frame.module == module) {
                wanted.push_back(&frame);
            }
        }
    }
    if (wanted.empty()) {
        return std::string();
    }
    std::string tool = platform::environment_variable("SLASH_SYMBOLIZER");
    const std::array<std::string, 3> kTools = {"llvm-symbolizer", "llvm-addr2line", "addr2line"};
    std::optional<platform::ProcessResult> ran;
    for (const std::string& candidate : kTools) {
        const std::string& program = tool.empty() ? candidate : tool;
        std::vector<std::string> args{program, "-f", "-C", "-e", full.value()};
        if (program.find("symbolizer") != std::string::npos) {
            args.insert(args.begin() + 1, {"--output-style=GNU", "--no-inlines"});
        }
        for (const Frame* frame : wanted) {
            args.push_back(hex(base + frame->offset));
        }
        platform::ProcessOptions options;
        options.tail_lines = static_cast<int>((wanted.size() * 2) + 4);
        options.max_line_length = 0;
        auto result = platform::run_process(args, options);
        if (result && result.value().exit_code == 0) {
            ran = std::move(result).value();
            tool = program;
            break;
        }
        if (!tool.empty()) {
            break;
        }
    }
    if (!ran) {
        return make_error(ErrorCode::NotFound,
                          "no symbolizer ran: install llvm-symbolizer or addr2line, or name one "
                          "in SLASH_SYMBOLIZER");
    }
    std::vector<std::string> lines;
    std::string_view rest = ran->tail;
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.emplace_back(line);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
    }
    for (std::size_t i = 0; i < wanted.size() && (2 * i) + 1 < lines.size(); ++i) {
        const std::string& name = lines[2 * i];
        const std::string& where = lines[(2 * i) + 1];
        if (!name.empty() && name != "??") {
            wanted[i]->function = name;
        }
        if (!where.starts_with("??")) {
            const std::size_t colon = where.rfind(':');
            const std::string_view line_text = colon == std::string::npos
                                                   ? std::string_view()
                                                   : std::string_view(where).substr(colon + 1);
            if (!line_text.empty() && line_text != "0" && line_text != "?") {
                const std::string_view number = line_text.substr(0, line_text.find(' '));
                wanted[i]->source =
                    project_path(std::string_view(where).substr(0, colon), sources) + ":" +
                    std::string(number);
            }
        }
    }
    return std::string(base_name(tool));
}

struct Group {
    std::string reason;
    std::vector<const Report*> reports;
};

std::string group_key(const Report& report) {
    std::string key = report.reason;
    for (std::size_t i = 0; i < std::min(kGroupFrames, report.frames.size()); ++i) {
        const Frame& frame = report.frames[i];
        key += '\n';
        key += frame.module;
        key += '+';
        key += frame.function.empty() ? std::to_string(frame.offset) : frame.function;
    }
    return key;
}

// The cause in the game's code: the first frame the symbolizer placed in one of the game's
// sources, else the first whose function the sources define.
json::Value cause(const Report& report, const std::vector<Definition>& definitions,
                  const std::vector<std::string>& sources) {
    for (std::size_t i = 0; i < report.frames.size(); ++i) {
        const Frame& frame = report.frames[i];
        const std::size_t colon = frame.source.rfind(':');
        if (colon == std::string::npos) {
            continue;
        }
        const std::string file = frame.source.substr(0, colon);
        if (std::ranges::find(sources, file) == sources.end()) {
            continue;
        }
        json::Value out;
        out["frame"] = static_cast<std::int64_t>(i);
        out["function"] = function_name(frame.function);
        out["file"] = file;
        out["line"] = std::atoll(frame.source.c_str() + colon + 1);
        out["from"] = "debug info";
        return out;
    }
    for (std::size_t i = 0; i < report.frames.size(); ++i) {
        const std::string name = function_name(report.frames[i].function);
        const Definition* best = nullptr;
        for (const Definition& definition : definitions) {
            if (definition.qualified == name) {
                best = &definition;
                break;
            }
            if (best == nullptr && same_function(name, definition.qualified)) {
                best = &definition;
            }
        }
        if (best != nullptr) {
            json::Value out;
            out["frame"] = static_cast<std::int64_t>(i);
            out["function"] = best->qualified;
            out["file"] = best->file;
            out["line"] = best->line;
            out["from"] = "definition";
            return out;
        }
    }
    return {};
}

json::Array strings(const std::set<std::string>& values) {
    json::Array out;
    for (const std::string& value : values) {
        if (!value.empty()) {
            out.emplace_back(value);
        }
    }
    return out;
}

Reply crash_analyze(Session& session, const json::Value& params) {
    std::string folder = ".slash/crashes/";
    if (const json::Value* given = params.find("folder"); given != nullptr) {
        folder = given->as_string();
    }
    if (!folder.empty() && !folder.ends_with('/')) {
        folder += '/';
    }
    std::int64_t limit = kDefaultLimit;
    if (const json::Value* given = params.find("limit"); given != nullptr) {
        limit = given->as_int();
    }
    const json::Value* symbols = params.find("symbols");
    if (symbols != nullptr && !session.allowed(Capability::Build)) {
        return Reply::failure(make_error(ErrorCode::PermissionDenied,
                                         "symbols runs a symbolizer, which needs the build "
                                         "capability"));
    }
    auto full = session.resolve_path(folder.empty() ? std::string_view(".") : folder);
    if (!full) {
        return Reply::failure(full.error());
    }
    std::vector<Report> reports;
    json::Array unreadable;
    // No folder yet means no crashes yet.
    if (auto names = platform::list_files(full.value(), [](std::string_view) { return false; });
        names) {
        for (const std::string& name : names.value()) {
            if (!name.ends_with(".crash.json")) {
                continue;
            }
            auto text = platform::read_file_in(full.value(), name);
            std::optional<Report> report = text ? read_report(name, text.value()) : std::nullopt;
            if (report) {
                reports.push_back(std::move(*report));
            } else {
                unreadable.emplace_back(name);
            }
        }
    }
    std::vector<std::string> sources;
    const std::vector<Definition> definitions = game_functions(session, sources);
    json::Value out;
    out["folder"] = folder;
    out["reports"] = static_cast<std::int64_t>(reports.size());
    if (symbols != nullptr) {
        auto ran = symbolize(session, symbols->as_string(), reports, sources);
        if (!ran) {
            return Reply::failure(ran.error());
        }
        if (!ran.value().empty()) {
            out["symbolizer"] = ran.value();
        }
    }

    std::map<std::string, Group> groups;
    for (const Report& report : reports) {
        Group& group = groups[group_key(report)];
        group.reason = report.reason;
        group.reports.push_back(&report);
    }
    std::vector<const Group*> ordered;
    ordered.reserve(groups.size());
    for (const auto& [key, group] : groups) {
        ordered.push_back(&group);
    }
    // Most reports first; among equals, the most recent.
    const auto newest = [](const Group& group) {
        std::string time;
        for (const Report* report : group.reports) {
            time = std::max(time, report->time);
        }
        return time;
    };
    std::ranges::stable_sort(ordered, [&](const Group* a, const Group* b) {
        if (a->reports.size() != b->reports.size()) {
            return a->reports.size() > b->reports.size();
        }
        return newest(*a) > newest(*b);
    });

    json::Array listed;
    for (const Group* group : ordered) {
        if (std::cmp_greater_equal(listed.size(), limit)) {
            break;
        }
        const Report* latest = group->reports.front();
        std::set<std::string> versions;
        std::set<std::string> platforms;
        std::string first = latest->time;
        for (const Report* report : group->reports) {
            versions.insert(report->game_version);
            platforms.insert(report->platform);
            first = std::min(first, report->time);
            if (report->time > latest->time) {
                latest = report;
            }
        }
        json::Value item;
        item["reason"] = group->reason;
        item["count"] = static_cast<std::int64_t>(group->reports.size());
        item["first"] = first;
        item["last"] = latest->time;
        item["game_versions"] = strings(versions);
        item["platforms"] = strings(platforms);
        if (json::Value found = cause(*latest, definitions, sources); !found.is_null()) {
            item["cause"] = std::move(found);
        }
        json::Array frames;
        for (std::size_t i = 0; i < std::min(kShownFrames, latest->frames.size()); ++i) {
            const Frame& frame = latest->frames[i];
            json::Value entry;
            entry["module"] = frame.module;
            entry["offset"] = static_cast<std::int64_t>(frame.offset);
            if (!frame.function.empty()) {
                entry["function"] = frame.function;
            }
            if (!frame.source.empty()) {
                entry["source"] = frame.source;
            }
            frames.push_back(std::move(entry));
        }
        item["frames"] = std::move(frames);
        json::Array log;
        const std::size_t from =
            latest->log.size() > kShownLog ? latest->log.size() - kShownLog : 0;
        for (std::size_t i = from; i < latest->log.size(); ++i) {
            log.emplace_back(latest->log[i]);
        }
        item["log"] = std::move(log);
        json::Array files;
        for (const Report* report : group->reports) {
            if (files.size() == kShownFiles) {
                break;
            }
            files.emplace_back(report->file);
        }
        item["files"] = std::move(files);
        listed.push_back(std::move(item));
    }
    out["groups"] = std::move(listed);
    out["group_count"] = static_cast<std::int64_t>(groups.size());
    if (!unreadable.empty()) {
        out["unreadable"] = std::move(unreadable);
    }
    return Reply::success(std::move(out));
}

} // namespace

void register_crash_commands(Registry& registry) {
    using enum Capability;
    json::Value folder = property("string", "The folder in the project the reports are in, such "
                                            "as one a player's reports were copied to. Default "
                                            ".slash/crashes/, where headless runs and tests "
                                            "write them.");
    json::Value symbols = property(
        "string", "A binary of the game with debug information, as a project path, such as the "
                  "build's game library or executable: the frames in a module of that file name "
                  "are named with file and line by llvm-symbolizer or addr2line (or the program "
                  "SLASH_SYMBOLIZER names). Needs the build capability.");
    json::Value limit = property("integer", "The most groups listed. Default 10.");
    limit["minimum"] = 1;
    registry.add({
        .name = "crash.analyze",
        .description =
            "Reads the crash reports games write and groups them by cause (the reason and the top "
            "of the stack), most reports first: each group's count, when it first and last "
            "happened, the game versions and platforms, the newest report's frames and last log "
            "lines, and the likely cause in the game's code: the first frame in a function the "
            "game's sources define, with its file and line.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"folder", std::move(folder)},
                                 {"symbols", std::move(symbols)},
                                 {"limit", std::move(limit)}}),
        .handler = crash_analyze,
    });
}

} // namespace slash::command
