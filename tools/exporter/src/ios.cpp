#include "ios.hpp"

#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/exporter/ios.hpp"
#include "slash/exporter/xml.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;
using detail::trimmed;

constexpr std::string_view kRuntimePrefix = "SimRuntime.iOS-";
constexpr int kMinimumIosMajor = 14;
constexpr std::size_t kHashLength = 40;
constexpr auto kTestTimeout = std::chrono::seconds(120);

#if defined(__x86_64__)
constexpr std::string_view kHostArchitecture = "x86_64";
#else
constexpr std::string_view kHostArchitecture = "arm64";
#endif

std::optional<std::string> run_tool(const std::vector<std::string>& args, int lines = 1) {
    platform::ProcessOptions process;
    process.tail_lines = lines;
    auto result = platform::run_process(args, process);
    if (!result || result.value().exit_code != 0) {
        return std::nullopt;
    }
    return trimmed(std::move(result).value().tail);
}

std::string last_lines(const std::string& text, std::size_t count) {
    std::size_t start = text.size();
    for (std::size_t seen = 0; start > 0 && seen <= count;) {
        --start;
        if (text[start] == '\n') {
            ++seen;
        }
    }
    return trimmed(text.substr(start == 0 ? 0 : start + 1));
}

std::vector<int> runtime_version(std::string_view key) {
    const std::size_t at = key.find(kRuntimePrefix);
    if (at == std::string_view::npos) {
        return {};
    }
    std::vector<int> parts;
    int value = 0;
    bool digits = false;
    for (const char c : key.substr(at + kRuntimePrefix.size())) {
        if (c >= '0' && c <= '9') {
            value = value * 10 + (c - '0');
            digits = true;
        } else if (c == '-' && digits) {
            parts.push_back(value);
            value = 0;
            digits = false;
        } else {
            return {};
        }
    }
    if (digits) {
        parts.push_back(value);
    }
    return parts;
}

std::string now_utc() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::array<char, 32> text{};
    const std::size_t size = std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return {text.data(), size};
}

struct Profile {
    fs::path file;
    fs::path plist;
    std::string name;
    std::string uuid;
    std::string team;
    std::string app_id;
    std::string expires;
    bool debuggable = false;
};

std::optional<Profile> read_profile(const fs::path& file, const fs::path& plist) {
    std::error_code error;
    fs::create_directories(plist.parent_path(), error);
    if (!run_tool({"security", "cms", "-D", "-i", file.string(), "-o", plist.string()})) {
        return std::nullopt;
    }
    const auto extract = [&](const std::string& key) {
        return run_tool({"plutil", "-extract", key, "raw", "-o", "-", plist.string()}).value_or("");
    };
    Profile profile;
    profile.file = file;
    profile.plist = plist;
    profile.name = extract("Name");
    profile.uuid = extract("UUID");
    profile.team = extract("TeamIdentifier.0");
    profile.app_id = extract("Entitlements.application-identifier");
    profile.expires = extract("ExpirationDate");
    profile.debuggable = extract("Entitlements.get-task-allow") == "true";
    return profile;
}

constexpr std::string_view kPrivacyFileTimestamp = "NSPrivacyAccessedAPICategoryFileTimestamp";
constexpr std::string_view kPrivacyFileTimestampReason = "C617.1";
constexpr std::array<std::string_view, 2> kProtectedProfileEntitlements{
    "application-identifier", "com.apple.developer.team-identifier"};

using PlistDict = std::vector<std::pair<std::string, XmlElement>>;

Result<PlistDict> validate_plist_dict_element(const XmlElement& dict, std::string_view context);

Result<void> validate_plist_value(const XmlElement& element, std::string_view context) {
    const std::string& name = element.name;
    if (name == "true" || name == "false") {
        if (!element.children.empty() || !element.text.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(context) + ": <" + name + "/> must be empty");
        }
        return {};
    }
    if (name == "string" || name == "integer" || name == "real" || name == "date" ||
        name == "data") {
        if (!element.children.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(context) + ": <" + name + "> cannot contain elements");
        }
        return {};
    }
    if (name == "array") {
        for (const XmlElement& item : element.children) {
            if (auto valid = validate_plist_value(item, context); !valid) {
                return valid.error();
            }
        }
        return {};
    }
    if (name == "dict") {
        auto parsed = validate_plist_dict_element(element, context);
        if (!parsed) {
            return parsed.error();
        }
        return {};
    }
    return make_error(ErrorCode::InvalidArgument,
                      std::string(context) + ": unsupported plist element <" + name + ">");
}

Result<PlistDict> validate_plist_dict_element(const XmlElement& dict, std::string_view context) {
    if (dict.name != "dict") {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(context) + ": expected <dict> element");
    }
    if (dict.children.size() % 2 != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(context) + ": <dict> has a key without a value");
    }
    PlistDict entries;
    entries.reserve(dict.children.size() / 2);
    std::set<std::string, std::less<>> seen;
    for (std::size_t i = 0; i < dict.children.size(); i += 2) {
        const XmlElement& key_el = dict.children[i];
        const XmlElement& val_el = dict.children[i + 1];
        if (key_el.name != "key" || !key_el.children.empty() || key_el.text.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(context) + ": expected non-empty <key> in <dict>");
        }
        if (!seen.insert(key_el.text).second) {
            return make_error(ErrorCode::InvalidArgument, std::string(context) +
                                                              ": duplicate plist key \"" +
                                                              key_el.text + "\"");
        }
        if (auto valid = validate_plist_value(val_el, context); !valid) {
            return valid.error();
        }
        entries.emplace_back(key_el.text, val_el);
    }
    return entries;
}

Result<PlistDict> parse_plist_dict(std::string_view xml_text, std::string_view context) {
    if (xml_text.starts_with("bplist00")) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(context) +
                              ": binary plists are not supported (XML plists only)");
    }
    auto parsed = parse_xml(xml_text);
    if (!parsed) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(context) + ": " + parsed.error().message);
    }
    const XmlElement& root = parsed.value();
    if (root.name != "plist" || root.children.size() != 1 || root.children.front().name != "dict") {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(context) + ": expected a <plist> containing a root <dict>");
    }
    return validate_plist_dict_element(root.children.front(), context);
}

XmlElement make_plist_leaf(std::string name, std::string text = {}) {
    XmlElement el;
    el.name = std::move(name);
    el.text = std::move(text);
    return el;
}

XmlElement make_plist_dict(const PlistDict& entries) {
    XmlElement dict;
    dict.name = "dict";
    dict.children.reserve(entries.size() * 2);
    for (const auto& [key, value] : entries) {
        dict.children.push_back(make_plist_leaf("key", key));
        dict.children.push_back(value);
    }
    return dict;
}

bool plist_elements_equal(const XmlElement& a, const XmlElement& b) {
    if (a.name != b.name) {
        return false;
    }
    if (a.name == "true" || a.name == "false") {
        return true;
    }
    if (a.name == "array") {
        if (a.children.size() != b.children.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.children.size(); ++i) {
            if (!plist_elements_equal(a.children[i], b.children[i])) {
                return false;
            }
        }
        return true;
    }
    if (a.name == "dict") {
        auto da = validate_plist_dict_element(a, "dict");
        auto db = validate_plist_dict_element(b, "dict");
        if (!da || !db) {
            return false;
        }
        const PlistDict& dict_a = da.value();
        const PlistDict& dict_b = db.value();
        if (dict_a.size() != dict_b.size()) {
            return false;
        }
        for (const auto& entry_a : dict_a) {
            bool matched = false;
            for (const auto& entry_b : dict_b) {
                if (entry_b.first == entry_a.first) {
                    if (!plist_elements_equal(entry_a.second, entry_b.second)) {
                        return false;
                    }
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                return false;
            }
        }
        return true;
    }
    return a.text == b.text;
}

void write_plist_value(const XmlElement& element, int indent, std::string& out) {
    const std::string pad(static_cast<std::size_t>(indent) * 4, ' ');
    if (element.name == "true" || element.name == "false") {
        out += pad + "<" + element.name + "/>\n";
        return;
    }
    if (element.name == "array") {
        if (element.children.empty()) {
            out += pad + "<array/>\n";
            return;
        }
        out += pad + "<array>\n";
        for (const XmlElement& child : element.children) {
            write_plist_value(child, indent + 1, out);
        }
        out += pad + "</array>\n";
        return;
    }
    if (element.name == "dict") {
        if (element.children.empty()) {
            out += pad + "<dict/>\n";
            return;
        }
        out += pad + "<dict>\n";
        for (std::size_t i = 0; i + 1 < element.children.size(); i += 2) {
            out += pad + "    <key>" + xml_escaped(element.children[i].text) + "</key>\n";
            write_plist_value(element.children[i + 1], indent + 1, out);
        }
        out += pad + "</dict>\n";
        return;
    }
    out += pad + "<" + element.name + ">" + xml_escaped(element.text) + "</" + element.name + ">\n";
}

std::string serialize_plist_dict(const PlistDict& entries) {
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                      "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                      "<plist version=\"1.0\">\n";
    write_plist_value(make_plist_dict(entries), 0, out);
    out += "</plist>\n";
    return out;
}

XmlElement* find_dict_value(PlistDict& entries, std::string_view key) {
    const auto found =
        std::ranges::find_if(entries, [&](const auto& pair) { return pair.first == key; });
    return found == entries.end() ? nullptr : &found->second;
}

void set_dict_default(PlistDict& entries, std::string_view key, XmlElement value) {
    if (find_dict_value(entries, key) == nullptr) {
        entries.emplace_back(std::string(key), std::move(value));
    }
}

XmlElement make_file_timestamp_entry() {
    XmlElement reasons;
    reasons.name = "array";
    reasons.children.push_back(make_plist_leaf("string", std::string(kPrivacyFileTimestampReason)));
    PlistDict entry;
    entry.emplace_back("NSPrivacyAccessedAPIType",
                       make_plist_leaf("string", std::string(kPrivacyFileTimestamp)));
    entry.emplace_back("NSPrivacyAccessedAPITypeReasons", std::move(reasons));
    return make_plist_dict(entry);
}

}

std::optional<Simulator> pick_simulator(const json::Value& list) {
    const json::Value* devices = list.is_object() ? list.find("devices") : nullptr;
    if (devices == nullptr || !devices->is_object()) {
        return std::nullopt;
    }
    std::optional<Simulator> best;
    std::vector<int> best_version;
    for (const auto& [runtime, entries] : devices->as_object()) {
        const std::vector<int> version = runtime_version(runtime);
        if (version.empty() || version.front() < kMinimumIosMajor || !entries.is_array()) {
            continue;
        }
        for (const json::Value& device : entries.as_array()) {
            if (!device.is_object()) {
                continue;
            }
            const std::string name = string_at(device, "name");
            const std::string type = string_at(device, "deviceTypeIdentifier");
            const json::Value* available = device.find("isAvailable");
            Simulator candidate{string_at(device, "udid"), name,
                                string_at(device, "state") == "Booted"};
            if (candidate.udid.empty() ||
                (type.find("iPhone") == std::string::npos && !name.starts_with("iPhone")) ||
                (available != nullptr && available->is_bool() && !available->as_bool())) {
                continue;
            }
            if (candidate.booted) {
                return candidate;
            }
            if (!best || version > best_version) {
                best = std::move(candidate);
                best_version = version;
            }
        }
    }
    return best;
}

Result<CodesignIdentity> find_codesign_identity(std::string_view identities,
                                                std::string_view wanted, std::string_view team) {
    std::vector<CodesignIdentity> matches;
    std::string_view rest = identities;
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        const std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        const std::size_t number = line.find(") ");
        if (number == std::string_view::npos) {
            continue;
        }
        const std::string_view entry = line.substr(number + 2);
        const std::size_t open = entry.find(" \"");
        const std::size_t close = entry.rfind('"');
        if (open != kHashLength || close == std::string_view::npos || close <= open + 1) {
            continue;
        }
        CodesignIdentity identity{std::string(entry.substr(0, open)),
                                  std::string(entry.substr(open + 2, close - open - 2))};
        const bool named = identity.name == wanted || identity.hash == wanted ||
                           identity.name.starts_with(std::string(wanted) + ":");
        const bool seen = std::ranges::any_of(
            matches, [&](const CodesignIdentity& match) { return match.hash == identity.hash; });
        if (named && !seen) {
            matches.push_back(std::move(identity));
        }
    }
    if (matches.size() == 1) {
        return matches.front();
    }
    if (matches.empty()) {
        return make_error(ErrorCode::NotFound,
                          "no \"" + std::string(wanted) +
                              "\" codesign identity is in the keychain; create one in Xcode "
                              "(Settings > Accounts > Manage Certificates) or import its .p12, "
                              "then check with \"security find-identity -v -p codesigning\"");
    }
    const std::string suffix = "(" + std::string(team) + ")";
    std::vector<CodesignIdentity> for_team;
    std::ranges::copy_if(matches, std::back_inserter(for_team), [&](const CodesignIdentity& match) {
        return match.name.ends_with(suffix);
    });
    if (for_team.size() == 1) {
        return for_team.front();
    }
    std::string names;
    for (const CodesignIdentity& match : matches) {
        names += (names.empty() ? "\"" : ", \"") + match.name + "\"";
    }
    return make_error(ErrorCode::InvalidArgument,
                      "several codesign identities match \"" + std::string(wanted) + "\": " +
                          names + "; set codesign_identity in the preset's ios section to one");
}

bool profile_covers(std::string_view app_id, std::string_view team, std::string_view bundle_id) {
    if (team.empty() || app_id.size() <= team.size() || !app_id.starts_with(team) ||
        app_id[team.size()] != '.') {
        return false;
    }
    const std::string_view pattern = app_id.substr(team.size() + 1);
    if (pattern.ends_with('*')) {
        return bundle_id.starts_with(pattern.substr(0, pattern.size() - 1));
    }
    return pattern == bundle_id;
}

namespace detail {

namespace {

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

int parse_digits(std::string_view text, std::size_t pos, std::size_t count) {
    int value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        value = value * 10 + (text[pos + i] - '0');
    }
    return value;
}

bool valid_iso8601_utc(std::string_view text) {
    if (text.size() != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != 'Z') {
        return false;
    }
    for (const std::size_t i :
         {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{5},
          std::size_t{6}, std::size_t{8}, std::size_t{9}, std::size_t{11}, std::size_t{12},
          std::size_t{14}, std::size_t{15}, std::size_t{17}, std::size_t{18}}) {
        if (!is_digit(text[i])) {
            return false;
        }
    }
    const int year = parse_digits(text, 0, 4);
    const int month = parse_digits(text, 5, 2);
    const int day = parse_digits(text, 8, 2);
    const int hour = parse_digits(text, 11, 2);
    const int minute = parse_digits(text, 14, 2);
    const int second = parse_digits(text, 17, 2);
    if (year < 1970 || month < 1 || month > 12 || day < 1 || hour > 23 || minute > 59 ||
        second > 59) {
        return false;
    }
    static constexpr std::array<int, 12> kDaysInMonth{31, 28, 31, 30, 31, 30,
                                                      31, 31, 30, 31, 30, 31};
    int max_day = kDaysInMonth[static_cast<std::size_t>(month - 1)];
    const bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    if (month == 2 && leap) {
        max_day = 29;
    }
    return day <= max_day;
}

bool safe_bundle_filename(std::string_view name) {
    return !name.empty() && name != "." && name != ".." &&
           name.find_first_of("/\\") == std::string_view::npos;
}

Result<void> copy_bundle_preserving_links(const fs::path& src, const fs::path& dst,
                                          const std::string& log_path) {
#if defined(__APPLE__)
    std::error_code error;
    platform::ProcessOptions process;
    process.log_path = log_path;
    process.tail_lines = 10;
    auto copied = platform::run_process(
        {"ditto", fs::absolute(src, error).string(), fs::absolute(dst, error).string()}, process);
    if (!copied || copied.value().exit_code != 0) {
        return make_error(ErrorCode::PlatformFailure, "could not copy " + display(src) + " to " +
                                                          display(dst) + ": " + tail_of(copied));
    }
    return {};
#else
    (void)log_path;
    std::error_code error;
    fs::create_directories(dst.parent_path(), error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure, "could not create " +
                                                          display(dst.parent_path()) + ": " +
                                                          error.message());
    }
    fs::copy(src, dst,
             fs::copy_options::recursive | fs::copy_options::copy_symlinks |
                 fs::copy_options::overwrite_existing,
             error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure, "could not copy " + display(src) + " to " +
                                                          display(dst) + ": " + error.message());
    }
    return {};
#endif
}

}

std::string ios_now_utc() {
    return now_utc();
}

std::string ios_build_config(bool debug, std::string_view package) {
    if (debug) {
        return "Debug";
    }
    if (package == kIosPackageXcarchive || package == kIosPackageAppStore) {
        return "RelWithDebInfo";
    }
    return "Release";
}

bool ios_should_install_strip(bool debug, std::string_view package) {
    return !debug && package != kIosPackageXcarchive && package != kIosPackageAppStore;
}

std::string ios_export_profile_ref(std::string_view profile_uuid, std::string_view profile_name) {
    return !profile_uuid.empty() ? std::string(profile_uuid) : std::string(profile_name);
}

std::vector<fs::path> ios_profile_search_dirs(const fs::path& home) {
    return {home / "Library" / "MobileDevice" / "Provisioning Profiles",
            home / "Library" / "Developer" / "Xcode" / "UserData" / "Provisioning Profiles"};
}

Result<fs::path> ensure_ios_profile_installed(const fs::path& source_profile,
                                              std::string_view profile_uuid, const fs::path& home) {
    if (!safe_bundle_filename(profile_uuid)) {
        return make_error(ErrorCode::InvalidArgument,
                          "provisioning profile UUID must be a single safe filename");
    }
    std::error_code error;
    const std::string filename = std::string(profile_uuid) + ".mobileprovision";
    const std::vector<fs::path> dirs = ios_profile_search_dirs(home);
    fs::path first_existing;
    std::vector<fs::path> missing_dirs;
    for (const fs::path& dir : dirs) {
        const fs::path candidate = dir / filename;
        if (fs::is_regular_file(candidate, error)) {
            if (first_existing.empty()) {
                first_existing = candidate;
            }
        } else {
            missing_dirs.push_back(dir);
        }
        error.clear();
    }
    const fs::path preferred = dirs.back() / filename;
    if (missing_dirs.empty()) {
        return preferred;
    }
    const fs::path copy_source = !first_existing.empty() ? first_existing : source_profile;
    if (!fs::is_regular_file(copy_source, error)) {
        return make_error(ErrorCode::NotFound,
                          "provisioning profile does not exist: " + display(copy_source));
    }
    for (const fs::path& target_dir : missing_dirs) {
        fs::create_directories(target_dir, error);
        if (error) {
            return make_error(ErrorCode::PlatformFailure,
                              "could not create " + display(target_dir) + ": " + error.message());
        }
        const fs::path target = target_dir / filename;
        std::error_code status_error;
        const fs::file_status existing_status = fs::symlink_status(target, status_error);
        if (!status_error && fs::exists(existing_status)) {
            continue;
        }
        fs::copy_file(copy_source, target, fs::copy_options::skip_existing, error);
        if (error) {
            return make_error(ErrorCode::PlatformFailure,
                              "could not install provisioning profile at " + display(target) +
                                  ": " + error.message());
        }
    }
    return preferred;
}

Result<fs::path> locate_exported_ipa(const fs::path& export_dir, std::string_view binary_name) {
    std::error_code error;
    if (!binary_name.empty()) {
        const fs::path expected = export_dir / (std::string(binary_name) + ".ipa");
        if (fs::is_regular_file(expected, error)) {
            return expected;
        }
        error.clear();
    }
    std::vector<fs::path> ipas;
    for (auto it = fs::directory_iterator(export_dir, error);
         !error && it != fs::directory_iterator(); it.increment(error)) {
        std::error_code status_error;
        const fs::file_status status = it->symlink_status(status_error);
        if (!status_error && !fs::is_symlink(status) && fs::is_regular_file(status) &&
            it->path().extension() == ".ipa") {
            ipas.push_back(it->path());
        }
    }
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not scan " + display(export_dir) + ": " + error.message());
    }
    if (ipas.empty()) {
        return make_error(ErrorCode::NotFound,
                          "xcodebuild -exportArchive did not produce an .ipa in " +
                              display(export_dir));
    }
    if (ipas.size() > 1) {
        return make_error(ErrorCode::InvalidArgument,
                          "xcodebuild -exportArchive produced multiple .ipa files in " +
                              display(export_dir) + "; expected one");
    }
    return ipas.front();
}

std::vector<std::string> ios_codesign_args(std::string_view identity, const fs::path& target_path,
                                           const fs::path& entitlements_path,
                                           bool generate_entitlement_der) {
    std::vector<std::string> args{"codesign", "--force", "--sign", std::string(identity)};
    if (identity == kAdHocIdentity) {
        args.emplace_back("--timestamp=none");
    } else {
        args.emplace_back("--timestamp");
    }
    if (!entitlements_path.empty()) {
        args.insert(args.end(), {"--entitlements", entitlements_path.string()});
        if (generate_entitlement_der) {
            args.emplace_back("--generate-entitlement-der");
        }
    }
    args.push_back(target_path.string());
    return args;
}

std::vector<fs::path> ios_dsym_targets(const fs::path& app_dir, std::string_view binary_name) {
    std::vector<fs::path> targets;
    std::error_code error;
    if (!binary_name.empty()) {
        const fs::path main_binary = app_dir / binary_name;
        const fs::file_status main_status = fs::symlink_status(main_binary, error);
        if (!error && !fs::is_symlink(main_status) && fs::is_regular_file(main_status)) {
            targets.push_back(main_binary);
        }
        error.clear();
    }
    std::vector<fs::path> framework_targets;
    const fs::path frameworks = app_dir / "Frameworks";
    const fs::file_status fw_dir_status = fs::symlink_status(frameworks, error);
    if (!error && !fs::is_symlink(fw_dir_status) && fs::is_directory(fw_dir_status)) {
        for (auto it = fs::directory_iterator(frameworks, error);
             !error && it != fs::directory_iterator(); it.increment(error)) {
            const fs::file_status status = it->symlink_status(error);
            if (error || fs::is_symlink(status)) {
                error.clear();
                continue;
            }
            const fs::path& entry = it->path();
            if (entry.extension() == ".dylib" && fs::is_regular_file(status)) {
                framework_targets.push_back(entry);
            } else if (entry.extension() == ".framework" && fs::is_directory(status)) {
                const fs::path inner = entry / entry.stem();
                const fs::file_status inner_status = fs::symlink_status(inner, error);
                if (!error && !fs::is_symlink(inner_status) && fs::is_regular_file(inner_status)) {
                    framework_targets.push_back(inner);
                }
                error.clear();
            }
        }
    }
    std::ranges::sort(framework_targets);
    targets.insert(targets.end(), framework_targets.begin(), framework_targets.end());
    return targets;
}

std::string ios_dsym_bundle_name(const fs::path& binary_path, const fs::path& app_dir,
                                 std::string_view main_binary_name) {
    if (!main_binary_name.empty() && binary_path == app_dir / main_binary_name) {
        return std::string(main_binary_name) + ".app.dSYM";
    }
    if (binary_path.parent_path().extension() == ".framework") {
        return binary_path.parent_path().filename().string() + ".dSYM";
    }
    return binary_path.filename().string() + ".dSYM";
}

std::vector<std::string> ios_dsymutil_args(const fs::path& binary_path,
                                           const fs::path& dsym_output_path) {
    return {"xcrun", "dsymutil", binary_path.string(), "-o", dsym_output_path.string()};
}

std::vector<std::string> ios_strip_args(const fs::path& binary_path) {
    return {"xcrun", "strip", "-S", "-x", binary_path.string()};
}

Result<std::string> ios_archive_info_plist(const IosArchiveInfo& info) {
    if (info.name.empty() || info.scheme_name.empty() || info.bundle_id.empty() ||
        info.short_version.empty() || info.bundle_version.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "xcarchive Info.plist is missing required metadata");
    }
    if (!safe_bundle_filename(info.app_bundle_name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "xcarchive Info.plist app_bundle_name must be a single filename");
    }
    if (info.architectures.empty() ||
        std::ranges::any_of(info.architectures,
                            [](const std::string& arch) { return arch.empty(); })) {
        return make_error(ErrorCode::InvalidArgument,
                          "xcarchive Info.plist requires at least one architecture");
    }
    if (!valid_iso8601_utc(info.creation_date_utc)) {
        return make_error(ErrorCode::InvalidArgument,
                          "xcarchive Info.plist creation_date_utc must be YYYY-MM-DDTHH:MM:SSZ");
    }
    XmlElement archs;
    archs.name = "array";
    for (const std::string& arch : info.architectures) {
        archs.children.push_back(make_plist_leaf("string", arch));
    }
    PlistDict app_props;
    app_props.emplace_back("ApplicationPath",
                           make_plist_leaf("string", "Applications/" + info.app_bundle_name));
    app_props.emplace_back("Architectures", std::move(archs));
    app_props.emplace_back("CFBundleIdentifier", make_plist_leaf("string", info.bundle_id));
    app_props.emplace_back("CFBundleShortVersionString",
                           make_plist_leaf("string", info.short_version));
    app_props.emplace_back("CFBundleVersion", make_plist_leaf("string", info.bundle_version));
    if (!info.signing_identity.empty()) {
        app_props.emplace_back("SigningIdentity", make_plist_leaf("string", info.signing_identity));
    }
    if (!info.team_id.empty()) {
        app_props.emplace_back("Team", make_plist_leaf("string", info.team_id));
    }

    PlistDict root;
    root.emplace_back("ArchiveVersion", make_plist_leaf("integer", "2"));
    root.emplace_back("CreationDate", make_plist_leaf("date", info.creation_date_utc));
    root.emplace_back("Name", make_plist_leaf("string", info.name));
    root.emplace_back("SchemeName", make_plist_leaf("string", info.scheme_name));
    root.emplace_back("ApplicationProperties", make_plist_dict(app_props));
    return serialize_plist_dict(root);
}

Result<void> stage_ios_xcarchive(const fs::path& app_dir, const fs::path& dsyms_dir,
                                 const fs::path& archive_dir, const IosArchiveInfo& info,
                                 const std::string& log_path) {
    auto plist = ios_archive_info_plist(info);
    if (!plist) {
        return plist.error();
    }
    std::error_code error;
    const fs::file_status app_status = fs::symlink_status(app_dir, error);
    if (error || fs::is_symlink(app_status) || !fs::is_directory(app_status)) {
        return make_error(ErrorCode::NotFound,
                          "xcarchive app bundle does not exist: " + display(app_dir));
    }
    fs::remove_all(archive_dir, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure, "could not remove existing " +
                                                          display(archive_dir) + ": " +
                                                          error.message());
    }
    const fs::path products_apps = archive_dir / "Products" / "Applications";
    const fs::path out_dsyms = archive_dir / "dSYMs";
    fs::create_directories(products_apps, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not create " + display(products_apps) + ": " + error.message());
    }
    fs::create_directories(out_dsyms, error);
    if (error) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not create " + display(out_dsyms) + ": " + error.message());
    }
    if (auto copied =
            copy_bundle_preserving_links(app_dir, products_apps / info.app_bundle_name, log_path);
        !copied) {
        return copied.error();
    }
    if (!dsyms_dir.empty()) {
        std::error_code dsyms_error;
        const fs::file_status dsyms_status = fs::symlink_status(dsyms_dir, dsyms_error);
        if (!dsyms_error && !fs::is_symlink(dsyms_status) && fs::is_directory(dsyms_status)) {
            std::vector<fs::path> bundles;
            std::error_code iter_error;
            for (auto it = fs::directory_iterator(dsyms_dir, iter_error);
                 !iter_error && it != fs::directory_iterator(); it.increment(iter_error)) {
                std::error_code status_error;
                const fs::file_status status = it->symlink_status(status_error);
                if (!status_error && !fs::is_symlink(status) && fs::is_directory(status) &&
                    it->path().extension() == ".dSYM") {
                    bundles.push_back(it->path());
                }
            }
            if (iter_error) {
                return make_error(ErrorCode::PlatformFailure, "could not scan dSYMs directory " +
                                                                  display(dsyms_dir) + ": " +
                                                                  iter_error.message());
            }
            std::ranges::sort(bundles);
            for (const fs::path& bundle : bundles) {
                if (auto copied = copy_bundle_preserving_links(
                        bundle, out_dsyms / bundle.filename(), log_path);
                    !copied) {
                    return copied.error();
                }
            }
        }
    }
    const fs::path info_path = archive_dir / "Info.plist";
    if (auto written = platform::write_file(info_path.string(), plist.value()); !written) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not write " + display(info_path) + ": " + written.error().message);
    }
    return {};
}

Result<std::string> ios_export_options_plist(const IosExportOptions& options) {
    if (options.method.empty() || options.team_id.empty() || options.signing_style.empty() ||
        options.bundle_id.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "ExportOptions.plist is missing required fields");
    }
    const std::string profile_ref =
        ios_export_profile_ref(options.profile_uuid, options.profile_name);
    if (options.signing_style == "manual" && profile_ref.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "ExportOptions.plist with manual signing requires a provisioning profile "
                          "UUID or name");
    }
    PlistDict root;
    root.emplace_back("method", make_plist_leaf("string", options.method));
    root.emplace_back("teamID", make_plist_leaf("string", options.team_id));
    root.emplace_back("signingStyle", make_plist_leaf("string", options.signing_style));
    if (!options.signing_certificate.empty()) {
        root.emplace_back("signingCertificate",
                          make_plist_leaf("string", options.signing_certificate));
    }
    if (!profile_ref.empty()) {
        PlistDict profiles;
        profiles.emplace_back(options.bundle_id, make_plist_leaf("string", profile_ref));
        root.emplace_back("provisioningProfiles", make_plist_dict(profiles));
    }
    root.emplace_back("uploadSymbols", make_plist_leaf(options.upload_symbols ? "true" : "false"));
    root.emplace_back("stripSwiftSymbols",
                      make_plist_leaf(options.strip_swift_symbols ? "true" : "false"));
    return serialize_plist_dict(root);
}

std::vector<std::string> ios_xcodebuild_export_args(const fs::path& archive_path,
                                                    const fs::path& export_dir,
                                                    const fs::path& export_options_plist) {
    return {"xcrun",
            "xcodebuild",
            "-exportArchive",
            "-archivePath",
            archive_path.string(),
            "-exportPath",
            export_dir.string(),
            "-exportOptionsPlist",
            export_options_plist.string()};
}

Result<std::string> ios_privacy_manifest_plist(std::string_view custom_xml) {
    PlistDict entries;
    if (!custom_xml.empty()) {
        auto parsed = parse_plist_dict(custom_xml, "PrivacyInfo.xcprivacy");
        if (!parsed) {
            return parsed.error();
        }
        entries = std::move(parsed).value();
    }
    set_dict_default(entries, "NSPrivacyTracking", make_plist_leaf("false"));
    set_dict_default(entries, "NSPrivacyTrackingDomains", make_plist_leaf("array"));
    set_dict_default(entries, "NSPrivacyCollectedDataTypes", make_plist_leaf("array"));

    XmlElement* api_types = find_dict_value(entries, "NSPrivacyAccessedAPITypes");
    if (api_types == nullptr) {
        XmlElement array;
        array.name = "array";
        array.children.push_back(make_file_timestamp_entry());
        entries.emplace_back("NSPrivacyAccessedAPITypes", std::move(array));
    } else {
        if (api_types->name != "array") {
            return make_error(ErrorCode::InvalidArgument,
                              "PrivacyInfo.xcprivacy: NSPrivacyAccessedAPITypes must be an "
                              "<array>");
        }
        bool found_timestamp = false;
        for (XmlElement& item : api_types->children) {
            if (item.name != "dict") {
                return make_error(ErrorCode::InvalidArgument,
                                  "PrivacyInfo.xcprivacy: NSPrivacyAccessedAPITypes entries must "
                                  "be <dict>");
            }
            auto parsed_item = validate_plist_dict_element(item, "PrivacyInfo.xcprivacy");
            if (!parsed_item) {
                return parsed_item.error();
            }
            PlistDict dict = std::move(parsed_item).value();
            const XmlElement* type = find_dict_value(dict, "NSPrivacyAccessedAPIType");
            if (type == nullptr || type->name != "string" || type->text != kPrivacyFileTimestamp) {
                continue;
            }
            found_timestamp = true;
            XmlElement* reasons = find_dict_value(dict, "NSPrivacyAccessedAPITypeReasons");
            if (reasons == nullptr) {
                XmlElement arr;
                arr.name = "array";
                arr.children.push_back(
                    make_plist_leaf("string", std::string(kPrivacyFileTimestampReason)));
                dict.emplace_back("NSPrivacyAccessedAPITypeReasons", std::move(arr));
                item = make_plist_dict(dict);
            } else if (reasons->name != "array") {
                return make_error(ErrorCode::InvalidArgument,
                                  "PrivacyInfo.xcprivacy: NSPrivacyAccessedAPITypeReasons must be "
                                  "an <array>");
            } else {
                const bool has_reason =
                    std::ranges::any_of(reasons->children, [](const XmlElement& reason) {
                        return reason.name == "string" &&
                               reason.text == kPrivacyFileTimestampReason;
                    });
                if (!has_reason) {
                    reasons->children.push_back(
                        make_plist_leaf("string", std::string(kPrivacyFileTimestampReason)));
                    item = make_plist_dict(dict);
                }
            }
            break;
        }
        if (!found_timestamp) {
            api_types->children.push_back(make_file_timestamp_entry());
        }
    }
    return serialize_plist_dict(entries);
}

Result<std::string> merge_ios_entitlements(std::string_view base_plist,
                                           std::string_view custom_plist) {
    PlistDict merged;
    if (!base_plist.empty()) {
        auto parsed = parse_plist_dict(base_plist, "provisioning profile entitlements");
        if (!parsed) {
            return parsed.error();
        }
        merged = std::move(parsed).value();
    }
    if (!custom_plist.empty()) {
        auto parsed = parse_plist_dict(custom_plist, "ios.entitlements");
        if (!parsed) {
            return parsed.error();
        }
        for (const auto& [key, value] : parsed.value()) {
            XmlElement* existing = find_dict_value(merged, key);
            const bool is_protected = std::ranges::find(kProtectedProfileEntitlements, key) !=
                                      kProtectedProfileEntitlements.end();
            if (existing != nullptr) {
                if (is_protected && !plist_elements_equal(*existing, value)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "ios.entitlements conflicts with provisioning profile for " +
                                          key);
                }
                *existing = value;
            } else {
                merged.emplace_back(key, value);
            }
        }
    }
    return serialize_plist_dict(merged);
}

bool prepare_ios(const IosOptions& ios, const std::string& bundle_id, bool debug,
                 const fs::path& work, IosSigning& signing, Failure& failure,
                 const fs::path& project_dir) {
    signing = IosSigning{};
    std::string custom_privacy_xml;
    if (!ios.privacy_manifest.empty()) {
        const fs::path privacy_path = project_dir / ios.privacy_manifest;
        auto read = platform::read_file(privacy_path.string());
        if (!read) {
            failure = {"options",
                       "the privacy manifest " + ios.privacy_manifest +
                           " named by the preset could not be read: " + read.error().message,
                       {}};
            return false;
        }
        custom_privacy_xml = std::move(read).value();
    }
    auto privacy = ios_privacy_manifest_plist(custom_privacy_xml);
    if (!privacy) {
        failure = {"options", privacy.error().message, {}};
        return false;
    }
    signing.privacy_manifest = std::move(privacy).value();

    std::string custom_entitlements_xml;
    if (!ios.entitlements.empty()) {
        const fs::path entitlements_path = project_dir / ios.entitlements;
        auto read = platform::read_file(entitlements_path.string());
        if (!read) {
            failure = {"options",
                       "the entitlements file " + ios.entitlements +
                           " named by the preset could not be read: " + read.error().message,
                       {}};
            return false;
        }
        custom_entitlements_xml = std::move(read).value();
        auto valid = merge_ios_entitlements("", custom_entitlements_xml);
        if (!valid) {
            failure = {"options", valid.error().message, {}};
            return false;
        }
    }

    if ((ios.package == kIosPackageXcarchive || ios.package == kIosPackageAppStore) &&
        ios.destination != kIosDevice) {
        failure = {
            "options", "ios.package \"" + ios.package + R"(" requires destination "device")", {}};
        return false;
    }
    if (ios.package == kIosPackageAppStore && debug) {
        failure = {"options",
                   "ios.package \"app-store\" requires a release build (App Store Connect does "
                   "not accept debug builds)",
                   {}};
        return false;
    }
    if (ios.package == kIosPackageAppStore &&
        (ios.codesign_identity == kAdHocIdentity || ios.team_id.empty())) {
        failure = {"options",
                   "ios.package \"app-store\" requires a real Apple Distribution signing identity, "
                   "team_id, and provisioning profile",
                   {}};
        return false;
    }

    const std::string sdk = ios.destination == kIosDevice ? "iphoneos" : "iphonesimulator";
    if (!run_tool({"xcrun", "--sdk", sdk, "--show-sdk-path"})) {
        failure = {"options",
                   "iOS exports need Xcode with its iOS SDK; install Xcode and select it with "
                   "\"sudo xcode-select -s /Applications/Xcode.app\"",
                   {}};
        return false;
    }
    if (ios.destination != kIosDevice) {
        return true;
    }
    signing.device = true;
    if (ios.codesign_identity == kAdHocIdentity) {
        if (!custom_entitlements_xml.empty()) {
            std::error_code error;
            const fs::path profiles = fs::absolute(work / "profiles", error);
            fs::create_directories(profiles, error);
            signing.entitlements = profiles / "entitlements.plist";
            auto merged = merge_ios_entitlements("", custom_entitlements_xml);
            if (!merged || !platform::write_file(signing.entitlements.string(), merged.value())) {
                failure = {"options", "could not write " + display(signing.entitlements), {}};
                return false;
            }
        }
        return true;
    }
    std::string wanted = ios.codesign_identity;
    if (wanted.empty()) {
        wanted = debug ? "Apple Development" : "Apple Distribution";
    }
    const std::optional<std::string> identities =
        run_tool({"security", "find-identity", "-v", "-p", "codesigning"}, 500);
    auto identity = find_codesign_identity(identities.value_or(""), wanted, ios.team_id);
    if (!identity) {
        failure = {"options", identity.error().message, {}};
        return false;
    }
    signing.identity = identity.value().hash;
    signing.identity_name = identity.value().name;

    std::error_code error;
    const fs::path profiles = fs::absolute(work / "profiles", error);
    fs::remove_all(profiles, error);
    const std::string now = now_utc();
    const std::string exact_id = ios.team_id + "." + bundle_id;
    std::optional<Profile> chosen;
    if (const std::string path = environment(kIosProvisioningProfile); !path.empty()) {
        chosen = read_profile(path, profiles / "chosen.plist");
        std::string problem;
        if (!chosen) {
            problem = "is not a provisioning profile";
        } else if (chosen->team != ios.team_id) {
            problem = "is for team " + chosen->team + ", not " + ios.team_id;
        } else if (!profile_covers(chosen->app_id, ios.team_id, bundle_id)) {
            problem = "covers " + chosen->app_id + ", not " + exact_id;
        } else if (chosen->expires <= now) {
            problem = "expired on " + chosen->expires;
        }
        if (!problem.empty()) {
            failure = {"options",
                       std::string(kIosProvisioningProfile) + " names " + path + ", which " +
                           problem,
                       {}};
            return false;
        }
    } else {
        const fs::path home = environment("HOME");
        int index = 0;
        for (const fs::path& folder : ios_profile_search_dirs(home)) {
            for (auto it = fs::directory_iterator(folder, error);
                 !error && it != fs::directory_iterator(); it.increment(error)) {
                if (it->path().extension() != ".mobileprovision") {
                    continue;
                }
                std::optional<Profile> profile =
                    read_profile(it->path(), profiles / (std::to_string(index++) + ".plist"));
                if (!profile || profile->team != ios.team_id ||
                    !profile_covers(profile->app_id, ios.team_id, bundle_id) ||
                    profile->expires <= now || profile->debuggable != debug) {
                    continue;
                }
                const bool exact = profile->app_id == exact_id;
                const bool chosen_exact = chosen && chosen->app_id == exact_id;
                if (!chosen || (exact && !chosen_exact) ||
                    (exact == chosen_exact && profile->expires > chosen->expires)) {
                    chosen = std::move(profile);
                }
            }
            error.clear();
        }
    }
    if (!chosen) {
        failure = {"options",
                   std::string("no ") + (debug ? "development" : "distribution") +
                       " provisioning profile for team " + ios.team_id + " covers " + bundle_id +
                       "; download one in Xcode (Settings > Accounts > Download Manual "
                       "Profiles) or from developer.apple.com and set " +
                       std::string(kIosProvisioningProfile) + " to its path",
                   {}};
        return false;
    }
    signing.profile = chosen->file;
    signing.profile_name = chosen->name;
    signing.profile_uuid = chosen->uuid;
    signing.entitlements = profiles / "entitlements.plist";
    if (!run_tool({"plutil", "-extract", "Entitlements", "xml1", "-o",
                   signing.entitlements.string(), chosen->plist.string()}) ||
        !run_tool({"plutil", "-replace", "application-identifier", "-string", exact_id,
                   signing.entitlements.string()})) {
        failure = {"options", "could not read the entitlements in " + display(chosen->file), {}};
        return false;
    }
    if (!custom_entitlements_xml.empty()) {
        auto base = platform::read_file(signing.entitlements.string());
        if (!base) {
            failure = {"options", "could not read " + display(signing.entitlements), {}};
            return false;
        }
        auto merged = merge_ios_entitlements(base.value(), custom_entitlements_xml);
        if (!merged) {
            failure = {"options", merged.error().message, {}};
            return false;
        }
        if (!platform::write_file(signing.entitlements.string(), merged.value())) {
            failure = {"options", "could not write " + display(signing.entitlements), {}};
            return false;
        }
    }
    return true;
}

std::vector<std::string> ios_configure_args(const IosOptions& ios, bool debug,
                                            const std::string& bundle_id) {
    const bool simulator = ios.destination == kIosSimulator;
    std::string architectures = "arm64";
    if (simulator) {
        architectures = debug ? std::string(kHostArchitecture) : "arm64;x86_64";
    }
    std::vector<std::string> args{
        "-DCMAKE_SYSTEM_NAME=iOS",
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=" + std::string(kIosDeploymentTarget),
        std::string("-DCMAKE_OSX_SYSROOT=") + (simulator ? "iphonesimulator" : "iphoneos"),
        "-DCMAKE_OSX_ARCHITECTURES=" + architectures,
        "-DSLASH_GAME_ID=" + bundle_id,
        "-DSLASH_IOS_BUILD=" + (ios.build_number > 0 ? std::to_string(ios.build_number) : ""),
        std::string("-DSLASH_IOS_USES_NON_EXEMPT_ENCRYPTION=") +
            (ios.uses_non_exempt_encryption ? "ON" : "OFF"),
    };
    if (!debug && (ios.package == kIosPackageXcarchive || ios.package == kIosPackageAppStore)) {
        args.emplace_back("-DSLASH_DEBUG_INFO=ON");
    }
    return args;
}

bool compile_ios_icons(const fs::path& catalog, const fs::path& app, std::string_view destination,
                       const fs::path& work, const platform::ProcessOptions& process,
                       Failure& failure) {
    std::error_code error;
    const std::string partial = fs::absolute(work / "icons.plist", error).string();
    return step("icons",
                {"xcrun",
                 "actool",
                 fs::absolute(catalog, error).string(),
                 "--compile",
                 fs::absolute(app, error).string(),
                 "--platform",
                 destination == kIosDevice ? "iphoneos" : "iphonesimulator",
                 "--minimum-deployment-target",
                 std::string(kIosDeploymentTarget),
                 "--app-icon",
                 "AppIcon",
                 "--target-device",
                 "iphone",
                 "--target-device",
                 "ipad",
                 "--output-partial-info-plist",
                 partial,
                 "--errors",
                 "--warnings",
                 "--output-format",
                 "human-readable-text"},
                process, failure) &&
           step("icons",
                {"/usr/libexec/PlistBuddy", "-c", "Merge " + partial,
                 fs::absolute(app / "Info.plist", error).string()},
                process, failure);
}

bool sign_ios_app(const IosSigning& signing, const fs::path& app,
                  const platform::ProcessOptions& process, Failure& failure) {
    std::error_code error;
    const fs::path bundle_path = fs::absolute(app, error);
    const std::string bundle = bundle_path.string();
    if (!signing.profile.empty()) {
        fs::copy_file(signing.profile, app / "embedded.mobileprovision",
                      fs::copy_options::overwrite_existing, error);
        if (error) {
            failure = {"sign", "could not embed the provisioning profile: " + error.message(), {}};
            return false;
        }
    }
    for (const fs::path& target : nested_code_sign_targets(bundle_path, true)) {
        if (!step("sign", ios_codesign_args(signing.identity, target), process, failure)) {
            return false;
        }
    }
    const std::vector<std::string> args = ios_codesign_args(
        signing.identity, bundle_path, signing.entitlements, !signing.profile.empty());
    return step("sign", args, process, failure) &&
           step("sign", {"codesign", "--verify", "--strict", bundle}, process, failure);
}

bool package_ipa(const fs::path& app, const fs::path& ipa, const fs::path& work,
                 const platform::ProcessOptions& process, Failure& failure) {
    std::error_code error;
    const fs::path payload = fs::absolute(work / "ipa" / "Payload", error);
    fs::remove_all(payload.parent_path(), error);
    fs::create_directories(payload, error);
    if (error) {
        failure = {"package", "could not create " + display(payload) + ": " + error.message(), {}};
        return false;
    }
    return step("package",
                {"ditto", fs::absolute(app, error).string(), (payload / app.filename()).string()},
                process, failure) &&
           step("package",
                {"ditto", "-c", "-k", "--norsrc", "--keepParent", payload.string(),
                 fs::absolute(ipa, error).string()},
                process, failure);
}

bool export_ios_archive(const fs::path& archive, const IosExportOptions& options,
                        const std::string& binary_name, const fs::path& ipa_out,
                        const fs::path& work, const platform::ProcessOptions& process,
                        Failure& failure) {
    auto plist = ios_export_options_plist(options);
    if (!plist) {
        failure = {"package", plist.error().message, {}};
        return false;
    }
    std::error_code error;
    const fs::path export_dir = fs::absolute(work / "export-archive", error);
    fs::remove_all(export_dir, error);
    fs::create_directories(export_dir, error);
    if (error) {
        failure = {
            "package", "could not create " + display(export_dir) + ": " + error.message(), {}};
        return false;
    }
    const fs::path options_path = fs::absolute(work / "ExportOptions.plist", error);
    if (auto written = platform::write_file(options_path.string(), plist.value()); !written) {
        failure = {"package",
                   "could not write " + display(options_path) + ": " + written.error().message,
                   {}};
        return false;
    }
    const std::vector<std::string> args =
        ios_xcodebuild_export_args(fs::absolute(archive, error), export_dir, options_path);
    if (!step("package", args, process, failure)) {
        return false;
    }
    auto produced = locate_exported_ipa(export_dir, binary_name);
    if (!produced) {
        failure = {"package", produced.error().message, {}};
        return false;
    }
    fs::copy_file(produced.value(), ipa_out, fs::copy_options::overwrite_existing, error);
    if (error) {
        failure = {"package",
                   "could not copy exported .ipa to " + display(ipa_out) + ": " + error.message(),
                   {}};
        return false;
    }
    return true;
}

json::Value test_ios(const fs::path& app, const std::string& bundle_id, const fs::path& work,
                     const fs::path& log_path) {
    json::Value test;
    const std::optional<std::string> list =
        run_tool({"xcrun", "simctl", "list", "devices", "available", "--json"}, 100000);
    if (!list) {
        test["skipped"] = "xcrun simctl is not available; install Xcode";
        return test;
    }
    auto parsed = json::parse(*list);
    const std::optional<Simulator> simulator =
        parsed ? pick_simulator(parsed.value()) : std::nullopt;
    if (!simulator) {
        test["skipped"] = "no iPhone Simulator with iOS 14 or newer is installed; add one in "
                          "Xcode (Settings > Components)";
        return test;
    }
    test["device"] = simulator->name;

    log::info("export step", {{"step", "test"}});
    platform::ProcessOptions process;
    process.log_path = log_path.string();
    process.tail_lines = 20;
    const auto run = [&](const std::vector<std::string>& args) {
        return platform::run_process(args, process);
    };
    const auto succeeded = [](const Result<platform::ProcessResult>& result) {
        return result && result.value().exit_code == 0;
    };
    const auto failed = [&](const std::string& message,
                            const Result<platform::ProcessResult>& result) {
        test["passed"] = false;
        test["message"] = message;
        if (result) {
            test["tail"] = result.value().tail;
        }
        return test;
    };
    if (!simulator->booted) {
        auto booted = run({"xcrun", "simctl", "bootstatus", simulator->udid, "-b"});
        if (!succeeded(booted)) {
            return failed("could not boot the " + simulator->name + " Simulator", booted);
        }
    }
    const auto shut_down = [&] {
        if (!simulator->booted) {
            (void)run({"xcrun", "simctl", "shutdown", simulator->udid});
        }
    };
    std::error_code error;
    auto installed =
        run({"xcrun", "simctl", "install", simulator->udid, fs::absolute(app, error).string()});
    if (!succeeded(installed)) {
        shut_down();
        return failed("could not install the app in the Simulator", installed);
    }
    const fs::path out = fs::absolute(work / "test-stdout.log", error);
    const fs::path err = fs::absolute(work / "test-stderr.log", error);
    fs::remove(out, error);
    fs::remove(err, error);
    auto launched = run({"xcrun", "simctl", "launch", "--terminate-running-process",
                         "--stdout=" + out.string(), "--stderr=" + err.string(), simulator->udid,
                         bundle_id, "--headless", "--ticks", std::to_string(kTestTicks)});
    if (!succeeded(launched)) {
        shut_down();
        return failed("could not launch the app in the Simulator", launched);
    }
    const std::string started_line = trimmed(launched.value().tail);
    const std::string pid = started_line.substr(started_line.find_last_of(' ') + 1);

    const auto read_summary = [&] {
        auto text = platform::read_file(out.string());
        return text ? find_summary(text.value()) : std::nullopt;
    };
    const auto launched_at = std::chrono::steady_clock::now();
    std::optional<json::Value> summary;
    while (std::chrono::steady_clock::now() < launched_at + kTestTimeout) {
        summary = read_summary();
        if (summary) {
            break;
        }
        if (!run_tool({"ps", "-p", pid})) {
            summary = read_summary();
            break;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    shut_down();

    const bool passed = summary.has_value() && summary->find("ticks")->is_int() &&
                        summary->find("ticks")->as_int() == static_cast<std::int64_t>(kTestTicks);
    test["passed"] = passed;
    if (summary) {
        add_summary(test, *summary);
    }
    if (!passed) {
        test["message"] = summary ? "the game stopped early"
                                  : "the game exited or timed out without printing its summary";
        auto errors = platform::read_file(err.string());
        test["tail"] = errors ? last_lines(errors.value(), 20) : std::string();
    }
    return test;
}

}
}
