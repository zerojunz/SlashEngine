#include "slash/command/code.hpp"

#include "slash/command/session.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

json::Value path_data(std::string pointer) {
    json::Value data;
    data["path"] = std::move(pointer);
    return data;
}

Reply failure_at(std::string pointer, std::string message) {
    return Reply::failure(-32001, std::move(message), path_data(std::move(pointer)));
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
    constexpr std::array<std::string_view, 7> kSuffixes = {".cpp", ".cc", ".cxx", ".hpp",
                                                           ".hh",  ".h",  ".inl"};
    return std::ranges::any_of(kSuffixes,
                               [&](std::string_view suffix) { return path.ends_with(suffix); });
}

std::int64_t count_lines(std::string_view text) {
    if (text.empty()) {
        return 0;
    }
    const auto breaks = std::ranges::count(text, '\n');
    return static_cast<std::int64_t>(breaks + (text.ends_with('\n') ? 0 : 1));
}

// project.json's gameplay.sources: the folders and files of the game's C++.
std::vector<std::string> source_roots(Session& session) {
    std::vector<std::string> roots;
    auto text = session.read_project_file("project.json");
    if (!text) {
        return roots;
    }
    const std::optional<std::string>& found = text.value();
    if (!found) {
        return roots;
    }
    auto parsed = json::parse(*found);
    if (!parsed || !parsed.value().is_object()) {
        return roots;
    }
    const json::Value* gameplay = parsed.value().find("gameplay");
    const json::Value* sources =
        gameplay != nullptr && gameplay->is_object() ? gameplay->find("sources") : nullptr;
    if (sources == nullptr || !sources->is_array()) {
        return roots;
    }
    for (const json::Value& root : sources->as_array()) {
        if (root.is_string()) {
            roots.push_back(root.as_string());
        }
    }
    return roots;
}

bool in_sources(std::string_view path, const std::vector<std::string>& roots) {
    return std::ranges::any_of(roots, [&](const std::string& root) { return inside(path, root); });
}

// The most a whole file read sends back; longer ones are read in parts (from, count).
constexpr std::size_t kMaxWholeRead = std::size_t{1} << 20U;

// A path as one spelling, so src/./a.cpp and src//a.cpp are the same file to undo and conflicts.
std::string tidy(std::string_view path) {
    if (path.starts_with('/')) {
        return std::string(path); // not the project's: resolve_path says so
    }
    std::string out;
    std::size_t at = 0;
    while (at <= path.size()) {
        const std::size_t end = std::min(path.find('/', at), path.size());
        const std::string_view part = path.substr(at, end - at);
        if (!part.empty() && part != ".") {
            out += (out.empty() ? "" : "/") + std::string(part);
        }
        at = end + 1;
    }
    return out;
}

// Whether the path, followed through links, ends up outside the project folder, as a link such
// as src/vendor -> /elsewhere would take it.
bool leads_out(const Session& session, std::string_view path) {
    std::error_code error;
    const std::filesystem::path root =
        std::filesystem::weakly_canonical(session.options().project_root, error);
    if (error) {
        return true;
    }
    const std::filesystem::path file =
        std::filesystem::weakly_canonical(root / std::filesystem::path(std::string(path)), error);
    if (error) {
        return true;
    }
    const auto [in_root, in_file] =
        std::mismatch(root.begin(), root.end(), file.begin(), file.end());
    (void)in_file;
    return in_root != root.end();
}

// Reads a source file for code.read, code.write and code.edit: the text, nullopt for none, or a
// failure naming /path.
Result<std::optional<std::string>> read_source(Session& session, std::string_view path) {
    if (!source_file(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(path) +
                              "\" is not C++: .cpp, .cc, .cxx, .hpp, .hh, .h or .inl");
    }
    if (auto resolved = session.resolve_path(path); !resolved) {
        return resolved.error();
    }
    if (leads_out(session, path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(path) + "\" leads out of the project through a link");
    }
    return session.read_project_file(path);
}

// Stages new text for a gameplay source, as one undo step.
Reply write_source(Session& session, const std::string& path, std::optional<std::string> before,
                   std::string after) {
    if (!in_sources(path, source_roots(session))) {
        return failure_at("/path", "\"" + path +
                                       "\" is not in project.json's gameplay.sources, so no "
                                       "build would compile it");
    }
    json::Value result;
    result["path"] = path;
    result["lines"] = count_lines(after);
    if (before && *before == after) {
        session.mark_unchanged();
        result["unchanged"] = true;
        return Reply::success(std::move(result));
    }
    if (!before) {
        result["created"] = true;
    }
    if (auto staged = session.stage_file(path, after); !staged) {
        return Reply::failure(staged.error());
    }
    session.add_undo_file(path, std::move(before), std::move(after));
    return Reply::success(std::move(result));
}

Reply code_list(Session& session, const json::Value& /*params*/) {
    const std::vector<std::string> roots = source_roots(session);
    json::Value result;
    json::Array listed_roots;
    for (const std::string& root : roots) {
        listed_roots.emplace_back(root);
    }
    result["sources"] = std::move(listed_roots);
    result["files"] = json::Array{};
    if (roots.empty()) {
        return Reply::success(std::move(result));
    }
    auto listed = platform::list_files(session.options().project_root, [](std::string_view folder) {
        return folder != "build/" && folder != ".slash/";
    });
    if (!listed) {
        return Reply::failure(listed.error());
    }
    for (const std::string& file : listed.value()) {
        if (!source_file(file) || !in_sources(file, roots)) {
            continue;
        }
        auto text = session.read_project_file(file);
        json::Value entry;
        entry["path"] = file;
        entry["lines"] = text && text.value() ? count_lines(*text.value()) : 0;
        result["files"].push_back(std::move(entry));
    }
    return Reply::success(std::move(result));
}

Reply code_read(Session& session, const json::Value& params) {
    const std::string path = tidy(params.find("path")->as_string());
    auto text = read_source(session, path);
    if (!text) {
        return failure_at("/path", text.error().message);
    }
    const std::optional<std::string>& found = text.value();
    if (!found) {
        return failure_at("/path", "no file \"" + path + "\"");
    }
    const std::string& whole = *found;
    json::Value result;
    result["path"] = path;
    result["lines"] = count_lines(whole);
    const json::Value* from = params.find("from");
    const json::Value* count = params.find("count");
    if (from == nullptr && count == nullptr) {
        if (whole.size() > kMaxWholeRead) {
            return failure_at(
                "/path", "\"" + path + "\" is over 1 MB: read it in parts, with from and count");
        }
        result["text"] = whole;
        return Reply::success(std::move(result));
    }
    // Lines from..from+count-1, counted from 1.
    const std::int64_t first = from != nullptr ? from->as_int() : 1;
    const std::int64_t wanted = count != nullptr ? count->as_int() : result["lines"].as_int();
    std::size_t at = 0;
    for (std::int64_t line = 1; line < first && at != std::string::npos; ++line) {
        at = whole.find('\n', at);
        at = at == std::string::npos ? at : at + 1;
    }
    std::size_t end = at;
    for (std::int64_t n = 0; n < wanted && end != std::string::npos && end < whole.size(); ++n) {
        end = whole.find('\n', end);
        end = end == std::string::npos ? end : end + 1;
    }
    result["from"] = first;
    result["text"] =
        at == std::string::npos
            ? std::string()
            : whole.substr(at, end == std::string::npos ? std::string::npos : end - at);
    return Reply::success(std::move(result));
}

Reply code_write(Session& session, const json::Value& params) {
    const std::string path = tidy(params.find("path")->as_string());
    auto before = read_source(session, path);
    if (!before) {
        return failure_at("/path", before.error().message);
    }
    return write_source(session, path, std::move(before).value(), params.find("text")->as_string());
}

Reply code_edit(Session& session, const json::Value& params) {
    const std::string path = tidy(params.find("path")->as_string());
    auto before = read_source(session, path);
    if (!before) {
        return failure_at("/path", before.error().message);
    }
    const std::optional<std::string>& found = before.value();
    if (!found) {
        return failure_at("/path", "no file \"" + path + "\": code.write makes one");
    }
    std::string text = *found;
    const json::Array& edits = params.find("edits")->as_array();
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const std::string& find = edits[i].find("find")->as_string();
        const std::string& replace = edits[i].find("replace")->as_string();
        const std::string pointer = "/edits/" + std::to_string(i) + "/find";
        if (find.empty()) {
            return failure_at(pointer, "find is empty");
        }
        const std::size_t at = text.find(find);
        if (at == std::string::npos) {
            const bool crlf = text.find("\r\n") != std::string::npos &&
                              find.find('\n') != std::string::npos &&
                              find.find("\r\n") == std::string::npos;
            return failure_at(pointer, crlf ? "not in the file: its lines end in \\r\\n, so "
                                              "find needs them too"
                                            : "not in the file as the edits before left it");
        }
        if (text.find(find, at + 1) != std::string::npos) {
            return failure_at(pointer, "found more than once: add the lines round it");
        }
        text.replace(at, find.size(), replace);
    }
    return write_source(session, path, std::move(before).value(), std::move(text));
}

json::Value path_param() {
    json::Value param;
    param["type"] = "string";
    param["description"] = "The file, relative to the project, such as src/game.cpp.";
    return param;
}

} // namespace

void register_code_commands(Registry& registry) {
    json::Value none;
    none["type"] = "object";
    none["additionalProperties"] = false;
    none["properties"] = json::Object{};
    registry.add({
        .name = "code.list",
        .description = "The game's C++ files: each .cpp, .cc, .cxx, .hpp, .hh, .h and .inl file "
                       "under project.json's gameplay.sources, with its line count, and the "
                       "sources themselves.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params = std::move(none),
        .handler = code_list,
    });

    json::Value read;
    read["type"] = "object";
    read["additionalProperties"] = false;
    read["required"] = json::Array{"path"};
    read["properties"]["path"] = path_param();
    read["properties"]["from"]["type"] = "integer";
    read["properties"]["from"]["minimum"] = 1;
    read["properties"]["from"]["description"] = "The first line to return, from 1.";
    read["properties"]["count"]["type"] = "integer";
    read["properties"]["count"]["minimum"] = 0;
    read["properties"]["count"]["description"] = "How many lines to return.";
    registry.add({
        .name = "code.read",
        .description = "A C++ file of the project's text, whole or the lines asked for, with "
                       "its line count. Files a command changed read as staged.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params = std::move(read),
        .handler = code_read,
    });

    json::Value write;
    write["type"] = "object";
    write["additionalProperties"] = false;
    write["required"] = json::Array{"path", "text"};
    write["properties"]["path"] = path_param();
    write["properties"]["text"]["type"] = "string";
    write["properties"]["text"]["description"] = "The file's whole new text.";
    registry.add({
        .name = "code.write",
        .description = "Writes a C++ file under project.json's gameplay.sources, making it if "
                       "need be, as one undo step. build.check then compiles it; gameplay.build "
                       "swaps the new code in.",
        .capabilities = {Capability::Edit, Capability::Filesystem},
        .effect = Effect::Edit,
        .params = std::move(write),
        .handler = code_write,
    });

    json::Value edit;
    edit["type"] = "object";
    edit["additionalProperties"] = false;
    edit["required"] = json::Array{"path", "edits"};
    edit["properties"]["path"] = path_param();
    edit["properties"]["edits"]["type"] = "array";
    edit["properties"]["edits"]["minItems"] = 1;
    edit["properties"]["edits"]["description"] =
        "Replacements, made in order: each find must occur exactly once in the text as the "
        "edits before left it.";
    json::Value& item = edit["properties"]["edits"]["items"];
    item["type"] = "object";
    item["additionalProperties"] = false;
    item["required"] = json::Array{"find", "replace"};
    item["properties"]["find"]["type"] = "string";
    item["properties"]["find"]["description"] = "The text to replace, as it is in the file.";
    item["properties"]["replace"]["type"] = "string";
    item["properties"]["replace"]["description"] = "What goes in its place; empty removes it.";
    registry.add({
        .name = "code.edit",
        .description = "Changes a C++ file under project.json's gameplay.sources by replacing "
                       "text, as one undo step: cheaper than code.write for a small change. Fails, "
                       "changing nothing, when a find is missing or found twice.",
        .capabilities = {Capability::Edit, Capability::Filesystem},
        .effect = Effect::Edit,
        .params = std::move(edit),
        .handler = code_edit,
    });
}

} // namespace slash::command
