#include "slash/history/remote.hpp"

#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/process.hpp"

#include <algorithm>
#include <filesystem>
#include <set>
#include <system_error>
#include <utility>

namespace slash::history {
namespace {

bool is_writer_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
           c == '_' || c == '-';
}

bool is_lower_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

bool is_absolute_path(std::string_view path) {
    return path.starts_with('/') || path.starts_with('\\') || (path.size() > 1 && path[1] == ':');
}

std::string strip_trailing_slashes(std::string path) {
    while (path.size() > 1 && (path.ends_with('/') || path.ends_with('\\'))) {
        if (path.size() == 3 && path[1] == ':') {
            break;
        }
        path.pop_back();
    }
    return path;
}

std::string resolve_path(std::string_view raw) {
    std::error_code ec;
    const std::filesystem::path input(raw);
    std::filesystem::path resolved = std::filesystem::weakly_canonical(input, ec);
    if (ec) {
        resolved = input.lexically_normal();
    }
    return strip_trailing_slashes(resolved.generic_string());
}

bool is_valid_http_url(std::string_view url) {
    std::string_view rest;
    if (url.starts_with("http://")) {
        rest = url.substr(7);
    } else if (url.starts_with("https://")) {
        rest = url.substr(8);
    } else {
        return false;
    }
    const std::size_t stop = rest.find_first_of("/?#");
    const std::string_view authority = rest.substr(0, stop);
    if (authority.empty()) {
        return false;
    }
    return std::ranges::all_of(url, [](char c) {
        const auto code = static_cast<unsigned char>(c);
        return code > 0x20U && code != 0x7FU;
    });
}

Result<std::unique_ptr<Remote>> open_http_remote(const Settings& settings,
                                                 const RemoteOptions& options) {
    if (!is_valid_http_url(settings.server)) {
        return make_error(ErrorCode::InvalidArgument,
                          "history server URL \"" + settings.server + "\" is not valid");
    }
    (void)options;
    return make_error(ErrorCode::PlatformFailure, "HTTP history remote is not yet wired");
}

class FolderRemote final : public Remote {
public:
    explicit FolderRemote(Store store) : owned_(std::move(store)), store_(&*owned_) {}
    explicit FolderRemote(Store* store) : store_(store) {}

    [[nodiscard]] const std::string& where() const override { return store_->dir(); }

    Result<std::map<std::string, std::int64_t>> heads() override {
        auto listed = store_->writers();
        if (!listed) {
            return listed.error();
        }
        std::map<std::string, std::int64_t> out;
        for (const Writer& writer : listed.value()) {
            if (!is_valid_writer_component(writer.machine) ||
                !is_valid_writer_component(writer.session)) {
                continue;
            }
            auto entries = store_->read_log(writer);
            if (!entries) {
                return entries.error();
            }
            out.insert_or_assign(writer.key(), static_cast<std::int64_t>(entries.value().size()));
        }
        return out;
    }

    Result<RemoteLines> lines(std::string_view writer, std::int64_t after,
                              std::size_t limit) override {
        const std::optional<Writer> parsed = parse_writer_key(writer);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history writer key \"" + std::string(writer) + "\"");
        }
        if (after < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "history lines offset \"after\" must be non-negative");
        }
        const std::size_t clamped =
            limit == 0 ? kDefaultLinesPerRequest : std::min(limit, kMaxLinesPerRequest);
        auto all = store_->read_log(*parsed);
        if (!all) {
            return all.error();
        }
        const std::vector<json::Value>& entries = all.value();
        const auto total = static_cast<std::int64_t>(entries.size());
        const auto start = static_cast<std::size_t>(std::min<std::int64_t>(after, total));
        const std::size_t end = std::min(entries.size(), start + clamped);

        RemoteLines result;
        result.writer = parsed->key();
        result.after = after;
        result.total = total;
        result.more = end < entries.size();
        result.lines.reserve(end - start);
        for (std::size_t i = start; i < end; ++i) {
            result.lines.push_back(entries[i]);
        }
        return result;
    }

    Result<std::vector<std::string>> missing(std::span<const std::string> hashes) override {
        if (hashes.size() > kMaxObjectsPerRequest) {
            return make_error(ErrorCode::InvalidArgument,
                              "too many object hashes in history missing request");
        }
        std::vector<std::string> out;
        std::set<std::string_view> seen;
        for (const std::string& hash : hashes) {
            if (!is_valid_object_hash(hash)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "invalid history object hash \"" + hash + "\"");
            }
            if (!seen.insert(hash).second) {
                continue;
            }
            if (!store_->has(hash)) {
                out.push_back(hash);
            }
        }
        return out;
    }

    Result<RemotePutResult> put(std::string_view writer, const std::vector<json::Value>& lines,
                                const std::map<std::string, std::string>& objects) override {
        const std::optional<Writer> parsed = parse_writer_key(writer);
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history writer key \"" + std::string(writer) + "\"");
        }
        if (lines.size() > kMaxLinesPerRequest) {
            return make_error(ErrorCode::InvalidArgument, "too many lines in history put request");
        }
        if (objects.size() > kMaxObjectsPerRequest) {
            return make_error(ErrorCode::InvalidArgument,
                              "too many objects in history put request");
        }
        for (const json::Value& line : lines) {
            if (!line.is_object()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "every line in a history put request must be a JSON object");
            }
        }
        std::size_t total_object_bytes = 0;
        for (const auto& [hash, bytes] : objects) {
            if (!is_valid_object_hash(hash)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "invalid history object hash \"" + hash + "\"");
            }
            if (bytes.size() > kMaxObjectBytes) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history object " + hash + " exceeds maximum allowed size");
            }
            if (total_object_bytes > kMaxRequestBodyBytes - bytes.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history put objects exceed maximum request size");
            }
            total_object_bytes += bytes.size();
            if (sha256_hex(bytes) != hash) {
                return make_error(ErrorCode::InvalidArgument,
                                  "history object " + hash + " does not match its SHA-256 hash");
            }
        }

        std::int64_t stored = 0;
        for (const auto& [hash, bytes] : objects) {
            const bool already_present = store_->has(hash);
            auto kept = store_->put(bytes);
            if (!kept) {
                return kept.error();
            }
            if (!already_present) {
                ++stored;
            }
        }

        std::int64_t appended = 0;
        for (const json::Value& line : lines) {
            auto written = store_->append(*parsed, line);
            if (!written) {
                return written.error();
            }
            ++appended;
        }

        auto after_log = store_->read_log(*parsed);
        if (!after_log) {
            return after_log.error();
        }
        return RemotePutResult{
            .stored = stored,
            .appended = appended,
            .total = static_cast<std::int64_t>(after_log.value().size()),
        };
    }

    Result<std::string> object(std::string_view hash) override {
        if (!is_valid_object_hash(hash)) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid history object hash \"" + std::string(hash) + "\"");
        }
        if (!store_->has(hash)) {
            return make_error(ErrorCode::NotFound,
                              "history object " + std::string(hash) + " was not found");
        }
        return store_->get(hash);
    }

private:
    std::optional<Store> owned_;
    Store* store_ = nullptr;
};

}

bool is_valid_writer_component(std::string_view part) {
    if (part.empty() || part.size() > kMaxWriterComponentBytes || part == "." || part == "..") {
        return false;
    }
    return std::ranges::all_of(part, is_writer_char);
}

std::optional<Writer> parse_writer_key(std::string_view key) {
    const std::size_t slash = key.find('/');
    if (slash == std::string_view::npos || key.find('/', slash + 1) != std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view machine = key.substr(0, slash);
    const std::string_view session = key.substr(slash + 1);
    if (!is_valid_writer_component(machine) || !is_valid_writer_component(session)) {
        return std::nullopt;
    }
    return Writer{std::string(machine), std::string(session)};
}

bool is_valid_object_hash(std::string_view hash) {
    constexpr std::size_t kHashLength = 64;
    return hash.size() == kHashLength && std::ranges::all_of(hash, is_lower_hex);
}

Result<std::unique_ptr<Remote>> open_folder_remote(const std::string& dir,
                                                   const std::string& local_store_dir) {
    if (dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "history remote folder path is empty");
    }
    const std::string resolved_dir = resolve_path(dir);
    if (!local_store_dir.empty()) {
        const std::string resolved_local = resolve_path(local_store_dir);
        if (resolved_dir == resolved_local) {
            return make_error(ErrorCode::InvalidArgument,
                              "history remote folder must differ from the local history store");
        }
    }
    auto store = Store::open(resolved_dir);
    if (!store) {
        return store.error();
    }
    return std::unique_ptr<Remote>(std::make_unique<FolderRemote>(std::move(store).value()));
}

Result<json::Value> answer_history_request(Store& store, std::string_view op,
                                           const json::Value& body) {
    if (!body.is_object()) {
        return make_error(ErrorCode::InvalidArgument, "request body must be a JSON object");
    }
    FolderRemote remote(&store);
    if (op == "heads") {
        auto result = remote.heads();
        if (!result) {
            return result.error();
        }
        json::Object heads_obj;
        for (const auto& [writer, count] : result.value()) {
            heads_obj[writer] = count;
        }
        return json::Value(json::Object{{"heads", json::Value(std::move(heads_obj))}});
    }
    if (op == "lines") {
        const json::Value* writer = body.find("writer");
        if (writer == nullptr || !writer->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "\"writer\" must be a string");
        }
        std::int64_t after = 0;
        if (const json::Value* after_val = body.find("after"); after_val != nullptr) {
            if (!after_val->is_int()) {
                return make_error(ErrorCode::InvalidArgument, "\"after\" must be an integer");
            }
            after = after_val->as_int();
        }
        std::size_t limit = kDefaultLinesPerRequest;
        if (const json::Value* limit_val = body.find("limit"); limit_val != nullptr) {
            if (!limit_val->is_int() || limit_val->as_int() < 0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "\"limit\" must be a non-negative integer");
            }
            limit = static_cast<std::size_t>(limit_val->as_int());
        }
        auto result = remote.lines(writer->as_string(), after, limit);
        if (!result) {
            return result.error();
        }
        json::Array line_array;
        line_array.reserve(result.value().lines.size());
        for (json::Value& line : result.value().lines) {
            line_array.push_back(std::move(line));
        }
        return json::Value(json::Object{
            {"writer", std::move(result.value().writer)},
            {"after", result.value().after},
            {"lines", std::move(line_array)},
            {"total", result.value().total},
            {"more", result.value().more},
        });
    }
    if (op == "missing") {
        const json::Value* list = body.find("objects");
        if (list == nullptr || !list->is_array()) {
            return make_error(ErrorCode::InvalidArgument, "\"objects\" must be an array");
        }
        std::vector<std::string> hashes;
        hashes.reserve(list->as_array().size());
        for (const json::Value& item : list->as_array()) {
            if (!item.is_string()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "every item in \"objects\" must be a string hash");
            }
            hashes.push_back(item.as_string());
        }
        auto result = remote.missing(hashes);
        if (!result) {
            return result.error();
        }
        json::Array missing_array;
        missing_array.reserve(result.value().size());
        for (std::string& hash : result.value()) {
            missing_array.emplace_back(std::move(hash));
        }
        return json::Value(json::Object{{"missing", std::move(missing_array)}});
    }
    if (op == "put") {
        const json::Value* writer = body.find("writer");
        if (writer == nullptr || !writer->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "\"writer\" must be a string");
        }
        std::vector<json::Value> line_vec;
        if (const json::Value* lines_val = body.find("lines"); lines_val != nullptr) {
            if (!lines_val->is_array()) {
                return make_error(ErrorCode::InvalidArgument, "\"lines\" must be an array");
            }
            if (lines_val->as_array().size() > kMaxLinesPerRequest) {
                return make_error(ErrorCode::InvalidArgument,
                                  "too many lines in history put request");
            }
            line_vec = lines_val->as_array();
        }
        std::map<std::string, std::string> objects;
        if (const json::Value* objs_val = body.find("objects"); objs_val != nullptr) {
            if (!objs_val->is_object()) {
                return make_error(ErrorCode::InvalidArgument, "\"objects\" must be an object");
            }
            if (objs_val->as_object().size() > kMaxObjectsPerRequest) {
                return make_error(ErrorCode::InvalidArgument,
                                  "too many objects in history put request");
            }
            constexpr std::size_t kMaxEncodedBytes = ((kMaxObjectBytes + 2) / 3) * 4;
            for (const auto& [hash, encoded] : objs_val->as_object()) {
                if (!is_valid_object_hash(hash)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "invalid history object hash \"" + hash + "\"");
                }
                if (!encoded.is_string()) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "object \"" + hash + "\" must be a base64 string");
                }
                if (encoded.as_string().size() > kMaxEncodedBytes) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "history object " + hash + " exceeds maximum allowed size");
                }
                auto decoded = base64_decode(encoded.as_string());
                if (!decoded) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "object \"" + hash + "\" is not valid base64");
                }
                objects.insert_or_assign(hash, std::move(*decoded));
            }
        }
        auto result = remote.put(writer->as_string(), line_vec, objects);
        if (!result) {
            return result.error();
        }
        return json::Value(json::Object{
            {"appended", result.value().appended},
            {"stored", result.value().stored},
            {"total", result.value().total},
        });
    }
    if (op == "object") {
        const json::Value* hash = body.find("hash");
        if (hash == nullptr || !hash->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "\"hash\" must be a string");
        }
        auto result = remote.object(hash->as_string());
        if (!result) {
            return result.error();
        }
        return json::Value(json::Object{
            {"hash", hash->as_string()},
            {"data", base64_encode(result.value())},
        });
    }
    return make_error(ErrorCode::NotFound, "unknown history operation \"" + std::string(op) + "\"");
}

Result<std::unique_ptr<Remote>> open_remote(const Settings& settings,
                                            const RemoteOptions& options) {
    if (settings.server.empty()) {
        return std::unique_ptr<Remote>{};
    }
    if (settings.server.starts_with("http://") || settings.server.starts_with("https://")) {
        if (!options.allow_network) {
            return make_error(ErrorCode::PermissionDenied, "the history server " + settings.server +
                                                               " needs the network capability");
        }
        return open_http_remote(settings, options);
    }
    std::string path = settings.server;
    if (path.starts_with("~/")) {
#if defined(_WIN32)
        const std::string home = platform::environment_variable("USERPROFILE");
#else
        const std::string home = platform::environment_variable("HOME");
#endif
        if (home.empty()) {
            return make_error(ErrorCode::NotFound, "the history remote folder \"" + path +
                                                       "\" is in the home folder, but HOME is not "
                                                       "set");
        }
        path = home + path.substr(1);
    } else if (!is_absolute_path(path) && !options.project_root.empty()) {
        std::string root = options.project_root;
        if (root.back() != '/' && root.back() != '\\') {
            root += '/';
        }
        path = root + path;
    }
    return open_folder_remote(path, options.local_store_dir);
}

}
