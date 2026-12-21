#include "steps.hpp"

#include "slash/core/log.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace slash::exporter::detail {

namespace fs = std::filesystem;

namespace {

std::atomic<std::uint64_t> g_list_counter{0};

bool is_control_or_nul(std::string_view text) {
    return std::ranges::any_of(text, [](char ch) {
        const auto byte = static_cast<unsigned char>(ch);
        return byte < 0x20U || byte == 0x7FU;
    });
}

bool has_drive_prefix(std::string_view text) {
    if (text.size() < 2 || text[1] != ':') {
        return false;
    }
    const char first = text[0];
    return (first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z');
}

bool is_absolute_archive_path(std::string_view text) {
    return text.starts_with('/') || text.starts_with('\\') || has_drive_prefix(text);
}

std::vector<std::string_view> split_path_parts(std::string_view text) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find_first_of("/\\", start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        if (end > start) {
            parts.push_back(text.substr(start, end - start));
        }
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    return parts;
}

std::ptrdiff_t entry_parent_depth(std::string_view entry) {
    while (!entry.empty() && (entry.back() == '/' || entry.back() == '\\')) {
        entry.remove_suffix(1);
    }
    std::ptrdiff_t depth = 0;
    const std::vector<std::string_view> parts = split_path_parts(entry);
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        if (parts[i] != ".") {
            ++depth;
        }
    }
    return depth;
}

bool relative_target_stays_within_root(std::ptrdiff_t start_depth, std::string_view target) {
    if (target.empty() || is_control_or_nul(target) || is_absolute_archive_path(target)) {
        return false;
    }
    std::ptrdiff_t depth = start_depth;
    for (const std::string_view part : split_path_parts(target)) {
        if (part == ".") {
            continue;
        }
        if (part == "..") {
            --depth;
            if (depth < 0) {
                return false;
            }
            continue;
        }
        ++depth;
    }
    return true;
}

bool is_within_root(const fs::path& candidate, const fs::path& root) {
    auto r = root.begin();
    auto c = candidate.begin();
    for (; r != root.end(); ++r, ++c) {
        if (c == candidate.end() || *r != *c) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> parse_listing_lines(std::string_view text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            lines.emplace_back(line);
        }
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

std::string ascii_lowercase(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        out += (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
    }
    return out;
}

std::string join_parts(const std::vector<std::string>& parts) {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            out += '/';
        }
        out += parts[i];
    }
    return out;
}

bool resolve_virtual_path(const std::unordered_map<std::string, std::string>& symlinks,
                          const std::vector<std::string_view>& base_parts, std::string_view target,
                          bool follow_final, std::vector<std::string>& resolved_out) {
    constexpr int kMaxSymlinkHops = 16;
    std::deque<std::string> pending;
    for (const std::string_view part : base_parts) {
        pending.emplace_back(part);
    }
    for (const std::string_view part : split_path_parts(target)) {
        pending.emplace_back(part);
    }
    std::vector<std::string> current;
    int hops = 0;
    while (!pending.empty()) {
        std::string part = std::move(pending.front());
        pending.pop_front();
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            if (current.empty()) {
                return false;
            }
            current.pop_back();
            continue;
        }
        current.push_back(std::move(part));
        if (follow_final || !pending.empty()) {
            const std::string key = ascii_lowercase(join_parts(current));
            const auto found = symlinks.find(key);
            if (found != symlinks.end()) {
                ++hops;
                if (hops > kMaxSymlinkHops) {
                    return false;
                }
                const std::string& link_target = found->second;
                if (link_target.empty() || is_control_or_nul(link_target) ||
                    is_absolute_archive_path(link_target)) {
                    return false;
                }
                current.pop_back();
                const std::vector<std::string_view> link_parts = split_path_parts(link_target);
                for (std::size_t i = link_parts.size(); i-- > 0;) {
                    pending.emplace_front(link_parts[i]);
                }
            }
        }
    }
    resolved_out = std::move(current);
    return true;
}

std::optional<std::string_view> extract_link_target(std::string_view line, std::string_view entry,
                                                    std::string_view separator) {
    const std::size_t first_sep = line.find(separator);
    if (first_sep == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t last_sep = line.rfind(separator);
    if (first_sep != last_sep) {
        return std::nullopt;
    }
    if (!entry.empty()) {
        const std::string marker = " " + std::string(entry) + std::string(separator);
        const std::size_t pos = line.rfind(marker);
        if (pos == std::string_view::npos || pos + 1 + entry.size() != last_sep) {
            return std::nullopt;
        }
        return line.substr(pos + marker.size());
    }
    return line.substr(last_sep + separator.size());
}

Result<void> validate_verbose_listing(std::span<const std::string> verbose_lines,
                                      std::span<const std::string> entries,
                                      std::string_view archive_label) {
    std::unordered_map<std::string, std::string> symlinks;
    const std::vector<std::string_view> empty_base;
    for (std::size_t i = 0; i < verbose_lines.size(); ++i) {
        const std::string_view line = verbose_lines[i];
        if (line.empty()) {
            continue;
        }
        const std::string_view entry =
            i < entries.size() ? std::string_view(entries[i]) : std::string_view();
        std::vector<std::string> parent_resolved;
        std::string leaf;
        if (!entry.empty()) {
            std::string_view trimmed_entry = entry;
            while (!trimmed_entry.empty() &&
                   (trimmed_entry.back() == '/' || trimmed_entry.back() == '\\')) {
                trimmed_entry.remove_suffix(1);
            }
            std::vector<std::string_view> parts;
            for (const std::string_view part : split_path_parts(trimmed_entry)) {
                if (part != ".") {
                    parts.push_back(part);
                }
            }
            if (!parts.empty()) {
                leaf = std::string(parts.back());
                parts.pop_back();
            }
            if (!resolve_virtual_path(
                    symlinks, empty_base,
                    join_parts(std::vector<std::string>(parts.begin(), parts.end())), true,
                    parent_resolved)) {
                return make_error(ErrorCode::InvalidArgument,
                                  std::string(archive_label) +
                                      ": archive entry traverses an escaping or looping symlink");
            }
        }
        const std::vector<std::string_view> parent_views(parent_resolved.begin(),
                                                         parent_resolved.end());
        if (line[0] == 'l') {
            const std::optional<std::string_view> target = extract_link_target(line, entry, " -> ");
            if (!target) {
                return make_error(ErrorCode::InvalidArgument,
                                  std::string(archive_label) + ": could not verify symlink entry");
            }
            if (target->empty() || is_control_or_nul(*target) ||
                is_absolute_archive_path(*target)) {
                return make_error(ErrorCode::InvalidArgument,
                                  std::string(archive_label) +
                                      ": archive symlink escapes extraction root");
            }
            std::vector<std::string> target_resolved;
            if (!resolve_virtual_path(symlinks, parent_views, *target, true, target_resolved)) {
                return make_error(ErrorCode::InvalidArgument,
                                  std::string(archive_label) +
                                      ": archive symlink escapes extraction root");
            }
            if (!leaf.empty()) {
                parent_resolved.push_back(leaf);
                symlinks[ascii_lowercase(join_parts(parent_resolved))] = std::string(*target);
            }
        } else if (line[0] == 'h') {
            const std::optional<std::string_view> target =
                extract_link_target(line, entry, " link to ");
            if (!target) {
                return make_error(ErrorCode::InvalidArgument,
                                  std::string(archive_label) + ": could not verify hardlink entry");
            }
            const std::vector<std::string> one = {std::string(*target)};
            if (auto checked = validate_archive_entries(one, archive_label); !checked) {
                return checked.error();
            }
            std::vector<std::string> target_resolved;
            if (!resolve_virtual_path(symlinks, empty_base, *target, true, target_resolved)) {
                return make_error(ErrorCode::InvalidArgument,
                                  std::string(archive_label) +
                                      ": archive hardlink escapes extraction root");
            }
        } else if (line[0] == '-' && line.find(" link to ") != std::string_view::npos) {
            const bool has_marker =
                entry.empty() ||
                line.find(" " + std::string(entry) + " link to ") != std::string_view::npos;
            if (has_marker) {
                const std::optional<std::string_view> target =
                    extract_link_target(line, entry, " link to ");
                if (!target) {
                    return make_error(ErrorCode::InvalidArgument,
                                      std::string(archive_label) +
                                          ": could not verify hardlink entry");
                }
                const std::vector<std::string> one = {std::string(*target)};
                if (auto checked = validate_archive_entries(one, archive_label); !checked) {
                    return checked.error();
                }
                std::vector<std::string> target_resolved;
                if (!resolve_virtual_path(symlinks, empty_base, *target, true, target_resolved)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      std::string(archive_label) +
                                          ": archive hardlink escapes extraction root");
                }
            }
        }
    }
    return {};
}

struct RemoveOnExit {
    fs::path path;
    ~RemoveOnExit() {
        std::error_code ignored;
        fs::remove(path, ignored);
    }
};

}

Result<void> audit_extracted_symlinks(const fs::path& destination, std::string_view archive_label) {
    std::error_code error;
    const fs::path root = fs::weakly_canonical(destination, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string(archive_label) +
                              ": could not resolve extraction root: " + error.message());
    }
    for (auto it = fs::recursive_directory_iterator(
             root, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const fs::file_status status = it->symlink_status(error);
        if (error) {
            return make_error(ErrorCode::PlatformFailure,
                              std::string(archive_label) +
                                  ": could not inspect extracted entry: " + error.message());
        }
        if (!fs::is_symlink(status)) {
            continue;
        }
        const fs::path target = fs::read_symlink(it->path(), error);
        if (error) {
            return make_error(ErrorCode::PlatformFailure,
                              std::string(archive_label) +
                                  ": could not read extracted symlink: " + error.message());
        }
        const std::string target_text = target.generic_string();
        if (target.is_absolute() || is_absolute_archive_path(target_text)) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(archive_label) +
                                  ": extracted symlink has an absolute target");
        }
        const fs::path rel_parent = it->path().parent_path().lexically_relative(root);
        const std::ptrdiff_t start_depth =
            (rel_parent.empty() || rel_parent == ".")
                ? 0
                : entry_parent_depth((rel_parent / "entry").generic_string());
        if (!relative_target_stays_within_root(start_depth, target_text)) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(archive_label) +
                                  ": extracted symlink escapes extraction root");
        }
        const fs::path resolved = fs::weakly_canonical(it->path().parent_path() / target, error);
        if (error) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(archive_label) +
                                  ": could not resolve extracted symlink: " + error.message());
        }
        if (!is_within_root(resolved, root)) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(archive_label) +
                                  ": extracted symlink resolves outside extraction root");
        }
    }
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string(archive_label) +
                              ": could not audit extracted files: " + error.message());
    }
    return {};
}

std::string display(const fs::path& path) {
    return path.lexically_normal().generic_string();
}

std::string absolute_text(const fs::path& path) {
    std::error_code error;
    return fs::absolute(path, error).lexically_normal().generic_string();
}

std::string environment(std::string_view name) {
    return platform::environment_variable(std::string(name));
}

std::filesystem::path slash_home_dir(std::string_view override_variable, std::string_view folder) {
    if (const std::string dir = environment(override_variable); !dir.empty()) {
        return dir;
    }
#ifdef _WIN32
    const std::string home = environment("USERPROFILE");
#else
    const std::string home = environment("HOME");
#endif
    return std::filesystem::path(home) / ".slash" / std::string(folder);
}

bool program_runs(const std::string& program) {
    auto result = platform::run_process({program, "--version"});
    return result && result.value().exit_code == 0;
}

std::string find_on_path(std::string_view name) {
    const std::string path = environment("PATH");
#ifdef _WIN32
    constexpr char kSeparator = ';';
    const std::string file = std::string(name) + ".exe";
#else
    constexpr char kSeparator = ':';
    const std::string file(name);
#endif
    std::size_t start = 0;
    std::error_code error;
    while (start <= path.size()) {
        std::size_t end = path.find(kSeparator, start);
        if (end == std::string::npos) {
            end = path.size();
        }
        if (end > start) {
            const fs::path candidate = fs::path(path.substr(start, end - start)) / file;
            if (fs::is_regular_file(candidate, error)) {
                return candidate.string();
            }
        }
        start = end + 1;
    }
    return {};
}

bool step(const std::string& name, const std::vector<std::string>& args,
          const platform::ProcessOptions& process, Failure& failure) {
    log::info("export step", {{"step", name}});
    auto result = platform::run_process(args, process);
    if (!result) {
        failure = {name, result.error().message, {}};
        return false;
    }
    if (result.value().exit_code != 0) {
        failure.step = name;
        failure.message = fs::path(args[0]).filename().string() + " failed with exit code " +
                          std::to_string(result.value().exit_code) + " during " + name;
        failure.details["tail"] = result.value().tail;
        return false;
    }
    return true;
}

namespace {

struct SignTarget {
    int depth = 0;
    std::string sort_key;
    fs::path path;
};

bool is_signable_bundle(const fs::path& path, std::error_code& error) {
    const std::string ext = path.extension().string();
    return (ext == ".framework" || ext == ".appex" || ext == ".xpc") &&
           fs::is_directory(path, error);
}

void collect_sign_targets_in_dir(const fs::path& container, int depth,
                                 std::vector<SignTarget>& out) {
    std::error_code error;
    const fs::file_status container_status = fs::symlink_status(container, error);
    if (error || fs::is_symlink(container_status) || !fs::is_directory(container_status)) {
        return;
    }
    std::vector<fs::path> entries;
    for (auto it = fs::directory_iterator(container, error);
         !error && it != fs::directory_iterator(); it.increment(error)) {
        const fs::file_status status = it->symlink_status(error);
        if (error || fs::is_symlink(status)) {
            error.clear();
            continue;
        }
        entries.push_back(it->path());
    }
    std::ranges::sort(entries);
    for (const fs::path& entry : entries) {
        std::error_code entry_error;
        const fs::file_status status = fs::symlink_status(entry, entry_error);
        if (entry_error || fs::is_symlink(status)) {
            continue;
        }
        if (entry.extension() == ".dylib" && fs::is_regular_file(status)) {
            out.push_back({depth, entry.generic_string(), entry});
            continue;
        }
        if (is_signable_bundle(entry, entry_error)) {
            for (const std::string_view sub :
                 {"PlugIns", "Extensions", "XPCServices", "Frameworks"}) {
                collect_sign_targets_in_dir(entry / sub, depth + 1, out);
            }
            const fs::path versions = entry / "Versions";
            const fs::file_status versions_status = fs::symlink_status(versions, entry_error);
            if (entry.extension() == ".framework" && !entry_error &&
                !fs::is_symlink(versions_status) && fs::is_directory(versions_status)) {
                std::vector<fs::path> version_dirs;
                for (auto vit = fs::directory_iterator(versions, entry_error);
                     !entry_error && vit != fs::directory_iterator(); vit.increment(entry_error)) {
                    const fs::file_status vstatus = vit->symlink_status(entry_error);
                    if (!entry_error && !fs::is_symlink(vstatus) && fs::is_directory(vstatus)) {
                        version_dirs.push_back(vit->path());
                    }
                    entry_error.clear();
                }
                std::ranges::sort(version_dirs);
                for (const fs::path& version_dir : version_dirs) {
                    for (const std::string_view sub :
                         {"PlugIns", "Extensions", "XPCServices", "Frameworks"}) {
                        collect_sign_targets_in_dir(version_dir / sub, depth + 1, out);
                    }
                }
            }
            out.push_back({depth, entry.generic_string(), entry});
        }
    }
}

std::vector<fs::path> sort_sign_targets(std::vector<SignTarget> collected) {
    std::ranges::sort(collected, [](const SignTarget& a, const SignTarget& b) {
        if (a.depth != b.depth) {
            return a.depth > b.depth;
        }
        return a.sort_key < b.sort_key;
    });
    std::vector<fs::path> result;
    result.reserve(collected.size());
    for (SignTarget& target : collected) {
        result.push_back(std::move(target.path));
    }
    return result;
}

void append_direct_framework_entries(const fs::path& frameworks, bool skip_symlinks,
                                     std::vector<SignTarget>& collected) {
    std::error_code error;
    const fs::file_status container_status = fs::symlink_status(frameworks, error);
    if (error || fs::is_symlink(container_status) || !fs::is_directory(container_status)) {
        return;
    }
    for (auto it = fs::directory_iterator(frameworks, error);
         !error && it != fs::directory_iterator(); it.increment(error)) {
        const fs::file_status status = it->symlink_status(error);
        if (error) {
            error.clear();
            continue;
        }
        if (skip_symlinks && (fs::is_symlink(status) ||
                              (!fs::is_regular_file(status) && !fs::is_directory(status)))) {
            continue;
        }
        const fs::path& item = it->path();
        const bool present = std::ranges::any_of(
            collected, [&](const SignTarget& target) { return target.path == item; });
        if (!present) {
            collected.push_back({1, item.generic_string(), item});
        }
    }
}

}

std::vector<fs::path> nested_code_sign_targets(const fs::path& bundle_root,
                                               bool include_direct_framework_entries) {
    std::vector<SignTarget> collected;
    for (const std::string_view sub : {"PlugIns", "Extensions", "XPCServices", "Frameworks"}) {
        collect_sign_targets_in_dir(bundle_root / sub, 1, collected);
    }
    if (include_direct_framework_entries) {
        append_direct_framework_entries(bundle_root / "Frameworks", true, collected);
    }
    return sort_sign_targets(std::move(collected));
}

std::vector<fs::path> nested_framework_sign_targets(const fs::path& frameworks) {
    std::error_code error;
    const fs::file_status container_status = fs::symlink_status(frameworks, error);
    if (error || fs::is_symlink(container_status) || !fs::is_directory(container_status)) {
        return {};
    }
    std::vector<SignTarget> collected;
    collect_sign_targets_in_dir(frameworks, 1, collected);
    append_direct_framework_entries(frameworks, false, collected);
    return sort_sign_targets(std::move(collected));
}

bool sign_nested(const fs::path& frameworks, const std::vector<std::string>& args,
                 const platform::ProcessOptions& process, Failure& failure) {
    for (const fs::path& item : nested_framework_sign_targets(frameworks)) {
        std::vector<std::string> sign = args;
        sign.push_back(item.string());
        if (!step("sign", sign, process, failure)) {
            return false;
        }
    }
    return true;
}

std::optional<json::Value> find_summary(const std::string& output) {
    std::size_t end = output.size();
    while (end > 0) {
        std::size_t start = output.rfind('\n', end - 1);
        start = start == std::string::npos ? 0 : start + 1;
        auto parsed = json::parse(std::string_view(output).substr(start, end - start));
        if (parsed && parsed.value().is_object() && parsed.value().find("ticks") != nullptr &&
            parsed.value().find("scene") != nullptr) {
            return std::move(parsed).value();
        }
        end = start == 0 ? 0 : start - 1;
    }
    return std::nullopt;
}

void add_summary(json::Value& test, const json::Value& summary) {
    for (const std::string_view key : {"ticks", "entities", "services", "xr", "plugins"}) {
        if (const json::Value* value = summary.find(key); value != nullptr) {
            test[std::string(key)] = *value;
        }
    }
}

std::uint64_t folder_bytes(const fs::path& folder) {
    std::uint64_t total = 0;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(folder, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (it->is_regular_file(error)) {
            total += it->file_size(error);
        }
    }
    return total;
}

bool skipped_folder(const fs::path& name) {
    const std::string text = name.string();
    return text.starts_with(".") || text == "build" || text == "game";
}

Result<void> validate_archive_entries(std::span<const std::string> entries,
                                      std::string_view archive_label) {
    const std::string label =
        archive_label.empty() ? std::string("archive") : std::string(archive_label);
    for (const std::string& entry : entries) {
        if (entry.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              label + ": archive contains an empty path");
        }
        if (entry.find('\0') != std::string::npos) {
            return make_error(ErrorCode::InvalidArgument,
                              label + ": archive entry contains a NUL byte");
        }
        if (is_control_or_nul(entry)) {
            return make_error(ErrorCode::InvalidArgument,
                              label + ": archive entry contains a control character");
        }
        if (is_absolute_archive_path(entry)) {
            std::string message = label;
            message += ": archive entry \"";
            message += entry;
            message += "\" is an absolute path";
            return make_error(ErrorCode::InvalidArgument, std::move(message));
        }
        for (const std::string_view part : split_path_parts(entry)) {
            if (part == "..") {
                std::string message = label;
                message += ": archive entry \"";
                message += entry;
                message += "\" escapes the extraction root";
                return make_error(ErrorCode::InvalidArgument, std::move(message));
            }
        }
    }
    return {};
}

Result<void> safe_unpack_archive(const fs::path& archive, const fs::path& destination,
                                 const std::string& log_path, bool use_system_tar) {
    std::error_code error;
    const fs::path abs_archive = fs::absolute(archive, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          display(archive) +
                              ": could not resolve archive path: " + error.message());
    }
    const fs::path abs_dest = fs::absolute(destination, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          display(destination) +
                              ": could not resolve destination path: " + error.message());
    }
    const std::string label = display(archive);
    const fs::path list_parent =
        abs_dest.parent_path().empty() ? fs::current_path(error) : abs_dest.parent_path();
    fs::create_directories(list_parent, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          label + ": could not prepare temporary folder: " + error.message());
    }
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::uint64_t serial = g_list_counter.fetch_add(1, std::memory_order_relaxed);
    const fs::path list_file =
        list_parent / (".slash-archive-list-" + std::to_string(platform::process_id()) + "-" +
                       std::to_string(stamp) + "-" + std::to_string(serial) + ".tmp");
    const RemoveOnExit remove_list{list_file};

    const auto capture_listing = [&](const std::vector<std::string>& args) -> Result<std::string> {
        std::error_code ignored;
        fs::remove(list_file, ignored);
        platform::ProcessOptions list_process;
        list_process.log_path = list_file.string();
        list_process.tail_lines = 5;
        auto listed = platform::run_process(args, list_process);
        if (!listed || listed.value().exit_code != 0) {
            return make_error(ErrorCode::PlatformFailure,
                              label + ": could not list archive entries: " + tail_of(listed));
        }
        auto contents = platform::read_file(list_file.string());
        if (!contents) {
            return make_error(ErrorCode::PlatformFailure,
                              label +
                                  ": could not read archive listing: " + contents.error().message);
        }
        return std::move(contents).value();
    };

    const std::vector<std::string> list_args =
        use_system_tar ? std::vector<std::string>{"tar", "-tf", abs_archive.string()}
                       : std::vector<std::string>{"cmake", "-E", "tar", "tf", abs_archive.string()};
    auto raw_entries = capture_listing(list_args);
    if (!raw_entries) {
        return raw_entries.error();
    }
    const std::vector<std::string> entries = parse_listing_lines(raw_entries.value());
    if (auto valid = validate_archive_entries(entries, label); !valid) {
        return valid.error();
    }

    const std::vector<std::string> verbose_args =
        use_system_tar
            ? std::vector<std::string>{"tar", "-tvf", abs_archive.string()}
            : std::vector<std::string>{"cmake", "-E", "tar", "tvf", abs_archive.string()};
    auto raw_verbose = capture_listing(verbose_args);
    if (!raw_verbose) {
        return raw_verbose.error();
    }
    const std::vector<std::string> verbose_lines = parse_listing_lines(raw_verbose.value());
    if (auto valid = validate_verbose_listing(verbose_lines, entries, label); !valid) {
        return valid.error();
    }

    fs::create_directories(abs_dest, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure, label + ": could not create " +
                                                          display(abs_dest) + ": " +
                                                          error.message());
    }
    const auto clean_dest = [&] {
        std::error_code ignored;
        fs::remove_all(abs_dest, ignored);
    };

    platform::ProcessOptions unpack_process;
    unpack_process.log_path = log_path;
    unpack_process.tail_lines = 5;
    if (!use_system_tar) {
        unpack_process.working_directory = abs_dest.string();
    }
    const std::vector<std::string> unpack_args =
        use_system_tar
            ? std::vector<std::string>{"tar", "-xf", abs_archive.string(), "-C", abs_dest.string()}
            : std::vector<std::string>{"cmake", "-E", "tar", "xf", abs_archive.string()};
    auto unpacked = platform::run_process(unpack_args, unpack_process);
    if (!unpacked || unpacked.value().exit_code != 0) {
        clean_dest();
        return make_error(ErrorCode::PlatformFailure,
                          label + ": could not unpack archive: " + tail_of(unpacked));
    }

    if (auto audited = audit_extracted_symlinks(abs_dest, label); !audited) {
        clean_dest();
        return audited.error();
    }
    return {};
}

}
