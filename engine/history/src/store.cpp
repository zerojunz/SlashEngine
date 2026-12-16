#include "slash/history/store.hpp"

#include "object_zlib.h"
#include "paths.hpp"

#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <utility>

namespace slash::history {
namespace {

constexpr int kFormat = 1;
constexpr std::size_t kHashLength = 64;
constexpr char kCodecIdentity = '0';
constexpr char kCodecZlib = 'z';
// A 'z' object is the codec byte, the raw size as 8 bytes little-endian, then the zlib stream.
constexpr std::size_t kZlibHeader = 1 + 8;
// Larger objects stay raw: reading one inflates into a buffer of its declared size, and a store
// synced from elsewhere must not be able to declare gigabytes. Also well inside stb's int maths.
constexpr std::size_t kMaxCompressedObject = std::size_t{64} * 1024 * 1024;

using detail::join_path;

// How many bytes before where a log was read to are kept, to tell that the log is still the one
// that was read when it has grown.
constexpr std::size_t kAnchorBytes = 64;
// A folder's modification time this close to when it was listed can't rule out a later change.
constexpr std::int64_t kDefaultMarginMs = 2000;
constexpr std::int64_t kNanosPerMilli = 1'000'000;

// What was read of one writer's log.
struct LogCache {
    platform::FileStamp stamp; // as of the read
    std::uint64_t offset = 0;  // after the last whole line
    std::string anchor;        // the bytes before offset, at most kAnchorBytes
    std::uint64_t epoch = 0;   // new whenever the log is read whole
    std::shared_ptr<std::vector<json::Value>> lines;
};

// What was found in one folder of the store.
struct FolderTotal {
    std::int64_t modified = 0;
    std::int64_t listed_at = 0;
    std::uint64_t bytes = 0; // its files' sizes, but where files grow
    std::vector<std::string> folders;
    std::vector<std::string> files; // kept only where files grow, to stat them again
};

struct SnapshotCache {
    platform::FileStamp stamp;
    bool valid = false;
    std::string time;
    json::Value manifest;
};

std::int64_t now_nanos() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Parses the whole lines of data from `start` on into `lines`; returns where the first byte that
// isn't in a whole line is. A line that isn't JSON is one cut off before the append that healed
// it; skipped quietly, since every read meets it again.
std::size_t parse_lines(std::string_view data, std::size_t start, std::vector<json::Value>& lines,
                        std::uint64_t& parsed) {
    while (start < data.size()) {
        const std::size_t end = data.find('\n', start);
        if (end == std::string_view::npos) {
            break; // A last line still being written, without its newline.
        }
        ++parsed;
        auto line = json::parse(data.substr(start, end - start));
        if (line) {
            lines.push_back(std::move(line).value());
        }
        start = end + 1;
    }
    return start;
}

std::string anchor_before(std::string_view data, std::size_t end) {
    const std::size_t take = std::min(kAnchorBytes, end);
    return std::string(data.substr(end - take, take));
}

// An object larger than this is compressed only if its first kCompressionProbe bytes are.
constexpr std::size_t kCompressionProbe = std::size_t{64} * 1024;

bool is_hash(std::string_view hash) {
    return hash.size() == kHashLength && std::ranges::all_of(hash, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

// Whether a zlib stream of bytes, with the object header, saves at least a tenth of them.
bool compresses(std::string_view bytes) {
    int compressed_size = 0;
    unsigned char* compressed =
        slash_history_deflate(reinterpret_cast<const unsigned char*>(bytes.data()),
                              static_cast<int>(bytes.size()), &compressed_size);
    const bool saves =
        compressed != nullptr && compressed_size > 0 &&
        (static_cast<std::size_t>(compressed_size) + kZlibHeader) * 10 <= bytes.size() * 9;
    slash_history_free(compressed);
    return saves;
}

std::string random_hex(std::size_t digits) {
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::random_device device;
    std::string out;
    out.reserve(digits);
    while (out.size() < digits) {
        const unsigned value = device();
        for (int i = 0; i < 8 && out.size() < digits; ++i) {
            out.push_back(kHex[(value >> (i * 4)) & 0xFU]);
        }
    }
    return out;
}

// Writes a file whole to a temporary name in the same folder, then moves it into place.
Result<void> write_atomic(const std::string& path, std::string_view contents) {
    const std::size_t separator = path.find_last_of('/');
    const std::string folder =
        separator == std::string::npos ? std::string() : path.substr(0, separator);
    const std::string temporary = join_path(folder, ".tmp-" + random_hex(16));
    auto written = platform::write_file(temporary, contents);
    if (!written) {
        (void)platform::remove_file(temporary);
        return written;
    }
    auto moved = platform::rename_file(temporary, path);
    if (!moved) {
        (void)platform::remove_file(temporary);
        return moved;
    }
    return {};
}

Result<void> ensure_folder(const std::string& path) {
    auto created = platform::create_directories(path);
    if (!created) {
        return created;
    }
    return {};
}

} // namespace

std::string Writer::key() const {
    return machine + "/" + session;
}

struct Store::Cache {
    std::mutex mutex;
    std::map<std::string, LogCache> logs; // by writer key
    std::uint64_t version = 0;            // up whenever a log's lines or the writers change
    std::shared_ptr<ChangeLog> changes;
    std::uint64_t changes_version = 0;          // the version `changes` was made from; 0 for none
    std::map<std::string, FolderTotal> folders; // by path under the store, "" for it
    std::map<std::string, SnapshotCache> snapshots; // by file name
    Stats stats;
    std::int64_t margin_ns = kDefaultMarginMs * kNanosPerMilli;
};

Store::Store(std::string dir) : dir_(std::move(dir)), cache_(std::make_unique<Cache>()) {}
Store::Store(Store&& other) noexcept = default;
Store& Store::operator=(Store&& other) noexcept = default;
Store::Store(const Store& other)
    : dir_(other.dir_), clean_logs_(other.clean_logs_), cache_(std::make_unique<Cache>()) {}
Store& Store::operator=(const Store& other) {
    if (this != &other) {
        dir_ = other.dir_;
        clean_logs_ = other.clean_logs_;
        cache_ = std::make_unique<Cache>();
    }
    return *this;
}
Store::~Store() = default;

Result<Store> Store::open(std::string dir) {
    auto made = platform::create_directories(dir);
    if (!made) {
        return made.error();
    }
    Store store(std::move(dir));
    const std::string format_path = join_path(store.dir_, "format.json");
    if (platform::exists(format_path)) {
        auto text = platform::read_file(format_path);
        if (!text) {
            return text.error();
        }
        auto document = json::parse(text.value());
        if (!document) {
            return make_error(ErrorCode::InvalidArgument,
                              "history store format.json is not valid JSON: " +
                                  document.error().message);
        }
        const json::Value* format = document.value().find("format");
        if (format == nullptr || !format->is_int()) {
            return make_error(ErrorCode::InvalidArgument,
                              "history store format.json has no integer \"format\"");
        }
        if (format->as_int() != kFormat) {
            return make_error(ErrorCode::InvalidArgument,
                              "history store format " + json::write(*format, json::Style::Compact) +
                                  " is not supported; expected format " + std::to_string(kFormat));
        }
    } else {
        // Written whole and moved into place, so a second process opening a new store at the
        // same moment reads either no file or the whole one.
        auto written =
            write_atomic(format_path, json::write(json::Value(json::Object{{"format", kFormat}}),
                                                  json::Style::Compact) +
                                          "\n");
        if (!written) {
            return written.error();
        }
    }
    for (const char* folder : {"objects", "logs", "snapshots"}) {
        if (auto ensured = ensure_folder(join_path(store.dir_, folder)); !ensured) {
            return ensured.error();
        }
    }
    return store;
}

bool Store::has_snapshot(std::string_view id) const {
    if (id.empty() || id.find('/') != std::string_view::npos ||
        id.find('\\') != std::string_view::npos) {
        return false;
    }
    return platform::exists(join_path(join_path(dir_, "snapshots"), std::string(id) + ".json"));
}

Result<std::string> Store::put(std::string_view bytes) {
    const std::string hash = sha256_hex(bytes);
    const std::size_t first = 2;
    const std::string folder = join_path(dir_, "objects/" + hash.substr(0, first));
    const std::string path = join_path(folder, hash.substr(first));
    if (platform::exists(path)) {
        return hash;
    }
    if (auto ensured = ensure_folder(folder); !ensured) {
        return ensured.error();
    }
    std::string contents;
    // A zlib stream is kept when it saves at least a tenth of the object's bytes; anything else
    // (incompressible data, an empty object, or one over kMaxCompressedObject) stays raw. An
    // object over kCompressionProbe is first judged by its start, so a large file that won't
    // shrink (an image, a sound) isn't deflated whole for nothing.
    if (!bytes.empty() && bytes.size() <= kMaxCompressedObject &&
        (bytes.size() <= kCompressionProbe || compresses(bytes.substr(0, kCompressionProbe)))) {
        int compressed_size = 0;
        unsigned char* compressed =
            slash_history_deflate(reinterpret_cast<const unsigned char*>(bytes.data()),
                                  static_cast<int>(bytes.size()), &compressed_size);
        if (compressed != nullptr && compressed_size > 0 &&
            (static_cast<std::size_t>(compressed_size) + kZlibHeader) * 10 <= bytes.size() * 9) {
            contents.reserve(kZlibHeader + static_cast<std::size_t>(compressed_size));
            contents.push_back(kCodecZlib);
            for (std::size_t byte = 0; byte < 8; ++byte) {
                contents.push_back(static_cast<char>((bytes.size() >> (8 * byte)) & 0xFFU));
            }
            contents.append(reinterpret_cast<const char*>(compressed),
                            static_cast<std::size_t>(compressed_size));
        }
        slash_history_free(compressed);
    }
    if (contents.empty()) {
        contents.reserve(1 + bytes.size());
        contents.push_back(kCodecIdentity);
        contents.append(bytes);
    }
    if (auto written = write_atomic(path, contents); !written) {
        return written.error();
    }
    return hash;
}

Result<std::string> Store::get(std::string_view hash) const {
    if (!is_hash(hash)) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(hash) + "\" is not a SHA-256 hash");
    }
    const std::string path = join_path(join_path(dir_, "objects/" + std::string(hash.substr(0, 2))),
                                       std::string(hash.substr(2)));
    auto contents = platform::read_file(path);
    if (!contents) {
        return contents.error();
    }
    const std::string& data = contents.value();
    const auto damaged = [&] {
        return make_error(ErrorCode::PlatformFailure,
                          "history object " + std::string(hash) + " is damaged");
    };
    std::string out;
    if (!data.empty() && data.front() == kCodecIdentity) {
        out = data.substr(1);
    } else if (!data.empty() && data.front() == kCodecZlib) {
        if (data.size() < kZlibHeader ||
            data.size() - kZlibHeader > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            return damaged();
        }
        std::uint64_t size = 0;
        for (std::size_t byte = 0; byte < 8; ++byte) {
            size |= static_cast<std::uint64_t>(static_cast<unsigned char>(data[1 + byte]))
                    << (8 * byte);
        }
        if (size == 0 || size > kMaxCompressedObject) {
            return damaged();
        }
        out.resize(static_cast<std::size_t>(size));
        const int inflated = slash_history_inflate(data.data() + kZlibHeader,
                                                   static_cast<int>(data.size() - kZlibHeader),
                                                   out.data(), static_cast<int>(size));
        if (inflated < 0 || static_cast<std::uint64_t>(inflated) != size) {
            return damaged();
        }
    } else {
        return make_error(ErrorCode::PlatformFailure,
                          "history object " + std::string(hash) + " has an unknown codec");
    }
    // Both codecs are checked against the name, so a damaged copy never reads as good bytes.
    if (sha256_hex(out) != hash) {
        return make_error(ErrorCode::PlatformFailure,
                          "history object " + std::string(hash) + " does not match its hash");
    }
    return out;
}

bool Store::has(std::string_view hash) const {
    if (!is_hash(hash)) {
        return false;
    }
    const std::string path = join_path(join_path(dir_, "objects/" + std::string(hash.substr(0, 2))),
                                       std::string(hash.substr(2)));
    return platform::exists(path);
}

Result<void> Store::append(const Writer& writer, const json::Value& line) {
    if (writer.machine.empty() || writer.session.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a history writer needs a machine and a session");
    }
    const std::string folder = join_path(dir_, "logs/" + writer.machine);
    if (auto ensured = ensure_folder(folder); !ensured) {
        return ensured.error();
    }
    const std::string path = join_path(folder, writer.session + ".jsonl");
    const std::string key = writer.key();
    std::string chunk;
    // Only this writer's session appends to its log, so after the first look its end is known:
    // each later append needn't read the whole file again.
    if (!clean_logs_.contains(key) && platform::exists(path)) {
        auto contents = platform::read_file(path);
        if (!contents) {
            return contents.error();
        }
        if (!contents.value().empty() && contents.value().back() != '\n') {
            chunk += '\n';
        }
    }
    chunk += json::write(line, json::Style::Compact);
    chunk += '\n';
    auto appended = platform::append_file(path, chunk);
    if (appended) {
        clean_logs_.insert(key);
    } else {
        clean_logs_.erase(key); // Part of the line may have been written.
    }
    return appended;
}

namespace {

// Reads on from where `entry` ended, if the file is still the one it was read from. False when
// it isn't (the bytes before the offset changed), so the caller reads it whole.
Result<bool> extend_log(Store::Stats& stats, std::uint64_t& version, LogCache& entry,
                        const std::string& path, const platform::FileStamp& stamp) {
    const std::size_t kept = entry.anchor.size();
    auto read = platform::read_file_from(path, entry.offset - kept);
    if (!read) {
        return read.error();
    }
    const std::string& bytes = read.value();
    stats.bytes_read += bytes.size();
    if (bytes.size() < kept || bytes.compare(0, kept, entry.anchor) != 0) {
        return false;
    }
    std::vector<json::Value> added;
    const std::size_t end = parse_lines(bytes, kept, added, stats.lines_parsed);
    if (!added.empty()) {
        if (entry.lines.use_count() > 1) {
            // Someone still holds the lines handed out before, which must not change.
            entry.lines = std::make_shared<std::vector<json::Value>>(*entry.lines);
        }
        for (json::Value& line : added) {
            entry.lines->push_back(std::move(line));
        }
        ++version;
    }
    entry.offset += end - kept;
    entry.anchor = anchor_before(bytes, end);
    entry.stamp = stamp;
    return true;
}

// Brings the cache of one log up to date with its file; null when there is no file.
Result<const LogCache*> refresh_log(Store::Stats& stats, std::uint64_t& version,
                                    std::map<std::string, LogCache>& logs, const std::string& path,
                                    const std::string& key) {
    const std::optional<platform::FileStamp> stamp = platform::file_stamp(path);
    const auto found = logs.find(key);
    if (!stamp) {
        if (found != logs.end()) {
            logs.erase(found);
            ++version;
        }
        return static_cast<const LogCache*>(nullptr);
    }
    if (found != logs.end()) {
        LogCache& entry = found->second;
        if (entry.stamp == *stamp) {
            return &entry;
        }
        // Logs only grow; one that did is read on from where it was. A log that shrank, or that
        // has the size it had at another time, was rewritten.
        if (stamp->size > entry.stamp.size) {
            auto extended = extend_log(stats, version, entry, path, *stamp);
            if (!extended) {
                return extended.error();
            }
            if (extended.value()) {
                return &entry;
            }
        }
    }
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    const std::string& data = text.value();
    stats.bytes_read += data.size();
    LogCache fresh;
    fresh.lines = std::make_shared<std::vector<json::Value>>();
    fresh.offset = parse_lines(data, 0, *fresh.lines, stats.lines_parsed);
    fresh.anchor = anchor_before(data, static_cast<std::size_t>(fresh.offset));
    fresh.stamp = *stamp;
    fresh.epoch = ++version; // unique, as the version only goes up
    const LogCache& kept = logs.insert_or_assign(key, std::move(fresh)).first->second;
    return &kept;
}

std::string log_path(const std::string& dir, const Writer& writer) {
    return join_path(join_path(dir, "logs/" + writer.machine), writer.session + ".jsonl");
}

} // namespace

Result<std::vector<json::Value>> Store::read_log(const Writer& writer) const {
    const std::lock_guard lock(cache_->mutex);
    auto log = refresh_log(cache_->stats, cache_->version, cache_->logs, log_path(dir_, writer),
                           writer.key());
    if (!log) {
        return log.error();
    }
    if (log.value() == nullptr) {
        return std::vector<json::Value>{};
    }
    return *log.value()->lines;
}

Result<Store::Logs> Store::logs() const {
    auto listed = writers();
    if (!listed) {
        return listed.error();
    }
    const std::lock_guard lock(cache_->mutex);
    Cache& cache = *cache_;
    Logs out;
    std::set<std::string> live;
    for (const Writer& writer : listed.value()) {
        auto log = refresh_log(cache.stats, cache.version, cache.logs, log_path(dir_, writer),
                               writer.key());
        if (!log) {
            return log.error();
        }
        if (log.value() != nullptr) {
            out.writers.push_back(
                {.writer = writer, .lines = log.value()->lines, .epoch = log.value()->epoch});
            live.insert(writer.key());
        }
    }
    // A log that was removed no longer counts.
    for (auto it = cache.logs.begin(); it != cache.logs.end();) {
        if (live.contains(it->first)) {
            ++it;
        } else {
            it = cache.logs.erase(it);
            ++cache.version;
        }
    }
    out.version = cache.version;
    return out;
}

std::shared_ptr<const ChangeLog> Store::cached_changes(std::uint64_t version) const {
    const std::lock_guard lock(cache_->mutex);
    return cache_->changes_version == version ? cache_->changes : nullptr;
}

std::shared_ptr<ChangeLog> Store::take_changes() const {
    const std::lock_guard lock(cache_->mutex);
    cache_->changes_version = 0;
    return std::exchange(cache_->changes, nullptr);
}

void Store::keep_changes(std::uint64_t version, std::shared_ptr<ChangeLog> changes) const {
    const std::lock_guard lock(cache_->mutex);
    cache_->changes = std::move(changes);
    cache_->changes_version = version;
}

Result<std::optional<std::int64_t>> Store::last_n(const Writer& writer) const {
    const std::string path =
        join_path(join_path(dir_, "logs/" + writer.machine), writer.session + ".jsonl");
    if (!platform::exists(path)) {
        return std::optional<std::int64_t>{};
    }
    // Entries are short, so the last one is nearly always in the first window; the window grows
    // until it reaches the start of a line, or of the file.
    std::size_t window = 4096;
    while (true) {
        auto tail = platform::read_file_tail(path, window);
        if (!tail) {
            return tail.error();
        }
        const std::string& data = tail.value();
        const bool whole = data.size() < window;
        // A last line without its newline is still being written, so lines end at a newline.
        std::size_t end = data.rfind('\n');
        while (end != std::string::npos) {
            const std::size_t previous = end == 0 ? std::string::npos : data.rfind('\n', end - 1);
            if (previous == std::string::npos && !whole) {
                break; // This line may start before the window.
            }
            const std::size_t start = previous == std::string::npos ? 0 : previous + 1;
            auto parsed = json::parse(std::string_view(data.data() + start, end - start));
            if (parsed && parsed.value().is_object()) {
                const json::Value* n = parsed.value().find("n");
                if (n != nullptr && n->is_int()) {
                    return std::optional<std::int64_t>(n->as_int());
                }
            }
            if (previous == std::string::npos) {
                break;
            }
            end = previous;
        }
        if (whole) {
            return std::optional<std::int64_t>{};
        }
        window *= 2;
    }
}

Result<std::vector<Writer>> Store::writers() const {
    const std::string folder = join_path(dir_, "logs");
    if (!platform::exists(folder)) {
        return std::vector<Writer>{};
    }
    auto files = platform::list_files(folder);
    if (!files) {
        return files.error();
    }
    std::vector<Writer> out;
    for (const std::string& file : files.value()) {
        if (!file.ends_with(".jsonl")) {
            continue;
        }
        const std::size_t separator = file.find('/');
        if (separator == std::string::npos || separator == 0) {
            continue;
        }
        const std::string machine = file.substr(0, separator);
        const std::string rest = file.substr(separator + 1);
        if (rest.find('/') != std::string::npos) {
            continue;
        }
        const std::string session = rest.substr(0, rest.size() - 6);
        if (session.empty()) {
            continue;
        }
        out.push_back(Writer{machine, session});
    }
    std::ranges::sort(out, {}, &Writer::key);
    return out;
}

Result<void> Store::put_snapshot(std::string_view id, const json::Value& manifest) {
    if (id.empty() || id.find('/') != std::string_view::npos ||
        id.find('\\') != std::string_view::npos) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(id) + "\" is not a snapshot ID");
    }
    const std::string folder = join_path(dir_, "snapshots");
    if (auto ensured = ensure_folder(folder); !ensured) {
        return ensured.error();
    }
    return write_atomic(join_path(folder, std::string(id) + ".json"),
                        json::write(manifest, json::Style::Compact));
}

namespace {

// Brings the cache of the snapshot manifests up to date with the folder: a manifest is read and
// parsed only when its file's stamp differs from the one it was read at.
Result<void> refresh_snapshots(Store::Stats& stats, std::map<std::string, SnapshotCache>& cache,
                               const std::string& folder) {
    std::set<std::string> present;
    if (platform::exists(folder)) {
        auto files = platform::list_files(folder, [](std::string_view) { return false; });
        if (!files) {
            return files.error();
        }
        for (const std::string& file : files.value()) {
            if (!file.ends_with(".json")) {
                continue;
            }
            const std::string path = join_path(folder, file);
            const std::optional<platform::FileStamp> stamp = platform::file_stamp(path);
            if (!stamp) {
                continue;
            }
            present.insert(file);
            const auto found = cache.find(file);
            if (found != cache.end() && found->second.stamp == *stamp) {
                continue;
            }
            auto text = platform::read_file(path);
            if (!text) {
                return text.error();
            }
            ++stats.manifests_parsed;
            SnapshotCache entry;
            entry.stamp = *stamp;
            auto parsed = json::parse(text.value());
            // Manifests are written whole, so one that isn't JSON isn't a snapshot of ours.
            if (parsed) {
                entry.valid = true;
                entry.time = json::string_at(parsed.value(), "time");
                entry.manifest = std::move(parsed).value();
            }
            cache.insert_or_assign(file, std::move(entry));
        }
    }
    for (auto it = cache.begin(); it != cache.end();) {
        it = present.contains(it->first) ? std::next(it) : cache.erase(it);
    }
    return {};
}

} // namespace

Result<std::vector<json::Value>> Store::snapshots() const {
    const std::lock_guard lock(cache_->mutex);
    if (auto refreshed =
            refresh_snapshots(cache_->stats, cache_->snapshots, join_path(dir_, "snapshots"));
        !refreshed) {
        return refreshed.error();
    }
    struct Found {
        const std::string* file;
        const SnapshotCache* snapshot;
    };
    std::vector<Found> found;
    for (const auto& [file, snapshot] : cache_->snapshots) {
        if (snapshot.valid) {
            found.push_back({.file = &file, .snapshot = &snapshot});
        }
    }
    std::ranges::sort(found, [](const Found& a, const Found& b) {
        if (a.snapshot->time != b.snapshot->time) {
            return a.snapshot->time < b.snapshot->time;
        }
        return std::string_view(*a.file).substr(0, a.file->size() - 5) <
               std::string_view(*b.file).substr(0, b.file->size() - 5); // the IDs
    });
    std::vector<json::Value> out;
    out.reserve(found.size());
    for (const Found& snapshot : found) {
        out.push_back(snapshot.snapshot->manifest);
    }
    return out;
}

Result<std::size_t> Store::snapshot_count() const {
    const std::lock_guard lock(cache_->mutex);
    if (auto refreshed =
            refresh_snapshots(cache_->stats, cache_->snapshots, join_path(dir_, "snapshots"));
        !refreshed) {
        return refreshed.error();
    }
    return static_cast<std::size_t>(std::ranges::count_if(
        cache_->snapshots, [](const auto& entry) { return entry.second.valid; }));
}

namespace {

// The size of one folder of the store and what is in it, listing it again only when its
// modification time moved or is too near the last listing to be trusted. Logs are the one place
// files grow without moving their folder's time, so the files there are stat'd every time.
std::uint64_t measure_folder(Store::Stats& stats, std::map<std::string, FolderTotal>& known,
                             std::map<std::string, FolderTotal>& next, const std::string& dir,
                             const std::string& relative, bool growing, std::int64_t now,
                             std::int64_t margin) {
    const std::string path = relative.empty() ? dir : join_path(dir, relative);
    const std::optional<std::int64_t> modified = platform::folder_modified(path);
    if (!modified) {
        return 0;
    }
    FolderTotal total;
    bool fresh = false;
    if (auto old = known.extract(relative); !old.empty()) {
        const FolderTotal& was = old.mapped();
        fresh = was.modified == *modified && was.modified + margin <= was.listed_at;
        if (fresh) {
            total = std::move(old.mapped());
        }
    }
    if (!fresh) {
        auto listing = platform::list_folder(path);
        if (!listing) {
            return 0;
        }
        ++stats.folders_listed;
        total = FolderTotal{};
        total.modified = *modified;
        total.listed_at = now;
        total.folders = std::move(listing.value().folders);
        for (const platform::FolderListing::File& file : listing.value().files) {
            total.bytes += file.size;
            if (growing) {
                total.files.push_back(file.name);
            }
        }
    } else if (growing) {
        total.bytes = 0;
        for (const std::string& file : total.files) {
            if (const auto stamp = platform::file_stamp(join_path(path, file))) {
                total.bytes += stamp->size;
            }
        }
    }
    std::uint64_t sum = total.bytes;
    for (const std::string& folder : total.folders) {
        std::string child = relative;
        child += folder;
        child += '/';
        sum += measure_folder(stats, known, next, dir, child, growing || child == "logs/", now,
                              margin);
    }
    next.emplace(relative, std::move(total));
    return sum;
}

} // namespace

std::uint64_t Store::bytes() const {
    const std::lock_guard lock(cache_->mutex);
    Cache& cache = *cache_;
    std::map<std::string, FolderTotal> next;
    // The time is taken before any listing, so a change after one is never taken for older.
    const std::uint64_t total = measure_folder(cache.stats, cache.folders, next, dir_, "", false,
                                               now_nanos(), cache.margin_ns);
    cache.folders = std::move(next);
    return total;
}

Store::Stats Store::stats() const {
    const std::lock_guard lock(cache_->mutex);
    return cache_->stats;
}

void Store::set_cache_margin(std::int64_t milliseconds) {
    const std::lock_guard lock(cache_->mutex);
    cache_->margin_ns = milliseconds * kNanosPerMilli;
}

const std::string& Store::dir() const noexcept {
    return dir_;
}

namespace {

// machine.json's ID, or why it can't be read.
Result<std::string> read_machine_id(const std::string& path) {
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    auto document = json::parse(text.value());
    if (!document) {
        return make_error(ErrorCode::InvalidArgument,
                          "machine.json is not valid JSON: " + document.error().message);
    }
    const json::Value* machine = document.value().find("machine");
    if (machine == nullptr || !machine->is_string() || machine->as_string().empty()) {
        return make_error(ErrorCode::InvalidArgument, "machine.json has no machine ID");
    }
    return machine->as_string();
}

} // namespace

Result<std::string> machine_id(std::string_view folder) {
    const std::string path = join_path(folder, "machine.json");
    // Written whole and moved into place, so an ID once made is read without a lock, even from a
    // folder this process may not write to (a sandbox).
    if (platform::exists(path)) {
        return read_machine_id(path);
    }
    if (!folder.empty()) {
        auto made = platform::create_directories(folder);
        if (!made) {
            return made.error();
        }
    }
    // Two processes starting at once must agree on one ID: the first makes it under the lock and
    // the other reads it.
    auto lock = platform::lock_file(join_path(folder, "machine.lock"));
    if (!lock) {
        return lock.error();
    }
    if (platform::exists(path)) {
        return read_machine_id(path);
    }
    const std::string id = random_hex(16);
    auto written = write_atomic(
        path, json::write(json::Value(json::Object{{"machine", id}}), json::Style::Compact) + "\n");
    if (!written) {
        return written.error();
    }
    return id;
}

} // namespace slash::history
