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
// How long a listing is trusted while its folder's time stays: past it the folder is listed again,
// so a file system that doesn't move a folder's time, or a tool that sets it back, hides a change
// for no longer.
constexpr std::int64_t kDefaultLifetimeMs = 30'000;
constexpr std::int64_t kNanosPerMilli = 1'000'000;

// Where the reading of one writer's log got to. The lines go to whoever asked for them (logs());
// only where they end is kept.
struct LogCache {
    platform::FileStamp stamp; // as of the last stat
    std::uint64_t offset = 0;  // after the last whole line
    std::string anchor;        // the bytes before offset, at most kAnchorBytes
    std::uint64_t epoch = 0;   // new whenever the log is read whole
    std::size_t lines = 0;     // the whole lines of JSON read in this epoch
};

// A folder's modification time when it was last listed, and when that was.
struct FolderSeen {
    std::int64_t modified = 0;
    std::int64_t listed_at = 0;
};

// The names one folder of logs held when it was listed.
struct Listed {
    FolderSeen seen;
    std::vector<std::string> names; // its subfolders ("logs/"), or its files ("logs/<machine>/")
};

// What was found in one folder of the store.
struct FolderTotal {
    FolderSeen seen;
    std::uint64_t bytes = 0; // its files' sizes, but where files grow
    std::vector<std::string> folders;
    std::vector<std::string> files; // kept only where files grow, to size them again
};

// What snapshot_count keeps of one manifest.
struct SnapshotCache {
    platform::FileStamp stamp;
    bool valid = false;
};

// Everything a Store keeps between calls.
struct CacheState {
    Store::Stats stats;
    std::int64_t margin_ns = kDefaultMarginMs * kNanosPerMilli;
    std::int64_t lifetime_ns = kDefaultLifetimeMs * kNanosPerMilli;
    std::uint64_t version = 0;            // up whenever a log's lines or the writers change
    std::map<std::string, LogCache> logs; // by writer key
    // Whether every log's stamp is the one the last logs() or whole_logs() took, and no bytes() or
    // append came since.
    bool log_sizes_fresh = false;
    std::shared_ptr<ChangeLog> changes;
    std::uint64_t changes_version = 0;          // the version `changes` was made from; 0 for none
    std::map<std::string, Listed> log_folders;  // "logs/" and each "logs/<machine>/"
    std::map<std::string, FolderTotal> folders; // by path under the store, "" for it
    std::optional<FolderSeen> snapshots_folder; // when snapshots/ was last listed
    std::map<std::string, SnapshotCache> snapshots; // by file name
};

// Whether a folder last listed as `seen` can't have changed since, now that its time is
// `modified` and the clock says `now`: its time hasn't moved, was far enough before the listing
// that a change in the same tick of the file system's clock would have moved it, and the listing
// is younger than the state's lifetime.
bool unchanged_since(const CacheState& state, const FolderSeen& seen, std::int64_t modified,
                     std::int64_t now) {
    return seen.modified == modified && seen.modified + state.margin_ns <= seen.listed_at &&
           now - seen.listed_at < state.lifetime_ns;
}

std::optional<platform::FileStamp> stat_file(Store::Stats& stats, const std::string& path) {
    ++stats.files_stated;
    return platform::file_stamp(path);
}

std::optional<std::int64_t> stat_folder(Store::Stats& stats, const std::string& path) {
    ++stats.folders_stated;
    return platform::folder_modified(path);
}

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
    std::mutex mutex; // a leaf: only file reads and stats run under it
    CacheState state;
};

Store::Store(std::string dir) : dir_(std::move(dir)) {}
Store::Store(Store&& other) noexcept = default;
Store& Store::operator=(Store&& other) noexcept = default;
Store::Store(const Store& other) : dir_(other.dir_), clean_logs_(other.clean_logs_) {}
Store& Store::operator=(const Store& other) {
    if (this != &other) {
        dir_ = other.dir_;
        clean_logs_ = other.clean_logs_;
        cache_.reset();
    }
    return *this;
}
Store::~Store() = default;

Store::Cache& Store::cache() const {
    if (cache_ == nullptr) {
        cache_ = std::make_unique<Cache>(); // first use, a copy, or a store that was moved from
    }
    return *cache_;
}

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
    {
        // The log grew past the size logs() last saw, so bytes() stats it again.
        Cache& kept = cache();
        const std::lock_guard lock(kept.mutex);
        kept.state.log_sizes_fresh = false;
    }
    if (appended) {
        clean_logs_.insert(key);
    } else {
        clean_logs_.erase(key); // Part of the line may have been written.
    }
    return appended;
}

namespace {

// Reads on from where `entry` ended, if the bytes before that are still the ones that were read,
// putting the lines read into `logged`. False when they aren't, so the caller reads the log whole.
Result<bool> extend_log(CacheState& state, LogCache& entry, const std::string& path,
                        const platform::FileStamp& stamp, Store::LoggedWriter& logged) {
    const std::size_t kept = entry.anchor.size();
    auto read = platform::read_file_from(path, entry.offset - kept);
    if (!read) {
        return read.error();
    }
    const std::string& bytes = read.value();
    state.stats.bytes_read += bytes.size();
    if (bytes.size() < kept || bytes.compare(0, kept, entry.anchor) != 0) {
        return false;
    }
    logged.epoch = entry.epoch;
    logged.start = entry.lines;
    const std::size_t end = parse_lines(bytes, kept, logged.lines, state.stats.lines_parsed);
    if (!logged.lines.empty()) {
        entry.lines += logged.lines.size();
        ++state.version;
    }
    entry.offset += end - kept;
    entry.anchor = anchor_before(bytes, end);
    entry.stamp = stamp;
    return true;
}

// Forgets a log that is no longer there.
void forget_log(CacheState& state, const std::string& key) {
    if (state.logs.erase(key) > 0) {
        ++state.version;
    }
}

// Brings the cache of one log up to date with its file, putting the lines read into `logged`;
// false when there is no file. With `whole`, the log is read whole whatever its stamp.
Result<bool> refresh_log(CacheState& state, const std::string& path, const std::string& key,
                         bool whole, Store::LoggedWriter& logged) {
    const std::optional<platform::FileStamp> stamp = stat_file(state.stats, path);
    if (!stamp) {
        forget_log(state, key);
        return false;
    }
    if (const auto found = state.logs.find(key); found != state.logs.end() && !whole) {
        LogCache& entry = found->second;
        if (entry.stamp == *stamp) {
            logged.epoch = entry.epoch;
            logged.start = entry.lines;
            return true;
        }
        // Logs only grow, so one that grew, or whose time alone moved, is read on from where it was
        // once the bytes before that are the ones read. One that shrank was rewritten.
        if (stamp->size >= entry.stamp.size) {
            auto extended = extend_log(state, entry, path, *stamp, logged);
            if (!extended) {
                if (!platform::exists(path)) {
                    forget_log(state, key); // removed since the stat
                    return false;
                }
                return extended.error();
            }
            if (extended.value()) {
                return true;
            }
        }
    }
    auto text = platform::read_file(path);
    if (!text) {
        if (!platform::exists(path)) {
            forget_log(state, key); // removed since the stat
            return false;
        }
        return text.error();
    }
    const std::string& data = text.value();
    state.stats.bytes_read += data.size();
    logged.lines.clear();
    logged.start = 0;
    LogCache fresh;
    fresh.offset = parse_lines(data, 0, logged.lines, state.stats.lines_parsed);
    fresh.lines = logged.lines.size();
    fresh.anchor = anchor_before(data, static_cast<std::size_t>(fresh.offset));
    fresh.stamp = *stamp;
    fresh.epoch = ++state.version; // unique, as the version only goes up
    logged.epoch = fresh.epoch;
    state.logs.insert_or_assign(key, std::move(fresh));
    return true;
}

std::string log_path(const std::string& dir, const Writer& writer) {
    return join_path(join_path(dir, "logs/" + writer.machine), writer.session + ".jsonl");
}

// The names in one folder of logs (its subfolders, or with `files` its files), taken from the last
// listing while the folder's time hasn't moved, and kept in `next`; null when there is no folder.
Result<const std::vector<std::string>*>
names_in(CacheState& state, std::map<std::string, Listed>& next, const std::string& dir,
         const std::string& relative, bool files, std::int64_t now) {
    const std::string path = join_path(dir, relative);
    const std::optional<std::int64_t> modified = stat_folder(state.stats, path);
    if (!modified) {
        return static_cast<const std::vector<std::string>*>(nullptr);
    }
    if (auto old = state.log_folders.extract(relative);
        !old.empty() && unchanged_since(state, old.mapped().seen, *modified, now)) {
        return &next.insert(std::move(old)).position->second.names;
    }
    auto listing = platform::list_folder(path);
    if (!listing) {
        if (!platform::exists(path)) {
            return static_cast<const std::vector<std::string>*>(nullptr); // removed since the stat
        }
        return listing.error();
    }
    ++state.stats.folders_listed;
    Listed listed;
    listed.seen = FolderSeen{.modified = *modified, .listed_at = now};
    if (files) {
        for (platform::FolderListing::File& file : listing.value().files) {
            listed.names.push_back(std::move(file.name));
        }
    } else {
        listed.names = std::move(listing.value().folders);
    }
    return &next.insert_or_assign(relative, std::move(listed)).first->second.names;
}

// Every writer with a log, sorted by key. A log is created, removed or renamed only in its
// machine's folder, and a machine's folder only in logs/, so each is listed again only when its
// time moved.
Result<std::vector<Writer>> list_writers(CacheState& state, const std::string& dir) {
    // The time is taken before any listing, so a change after one is never taken for older.
    const std::int64_t now = now_nanos();
    std::map<std::string, Listed> next;
    std::vector<Writer> out;
    auto machines = names_in(state, next, dir, "logs/", false, now);
    if (!machines) {
        return machines.error();
    }
    if (machines.value() != nullptr) {
        for (const std::string& machine : *machines.value()) {
            std::string folder = "logs/";
            folder += machine;
            folder += '/';
            auto sessions = names_in(state, next, dir, folder, true, now);
            if (!sessions) {
                return sessions.error();
            }
            if (sessions.value() == nullptr) {
                continue;
            }
            for (const std::string& file : *sessions.value()) {
                constexpr std::string_view kExtension = ".jsonl";
                if (file.size() > kExtension.size() && file.ends_with(kExtension)) {
                    out.push_back(Writer{machine, file.substr(0, file.size() - kExtension.size())});
                }
            }
        }
    }
    state.log_folders = std::move(next);
    std::ranges::sort(out, {}, &Writer::key);
    return out;
}

// Every writer's log brought up to date (see Store::logs), or with `whole` read whole.
Result<Store::Logs> read_logs(CacheState& state, const std::string& dir, bool whole) {
    state.log_sizes_fresh = false; // until every log's stamp is this call's
    auto listed = list_writers(state, dir);
    if (!listed) {
        return listed.error();
    }
    Store::Logs out;
    std::set<std::string> live;
    for (const Writer& writer : listed.value()) {
        Store::LoggedWriter logged;
        logged.writer = writer;
        std::string key = writer.key();
        auto present = refresh_log(state, log_path(dir, writer), key, whole, logged);
        if (!present) {
            return present.error();
        }
        if (present.value()) {
            out.writers.push_back(std::move(logged));
            live.insert(std::move(key));
        }
    }
    // A log that was removed no longer counts.
    for (auto it = state.logs.begin(); it != state.logs.end();) {
        if (live.contains(it->first)) {
            ++it;
        } else {
            it = state.logs.erase(it);
            ++state.version;
        }
    }
    state.log_sizes_fresh = true;
    out.version = state.version;
    return out;
}

} // namespace

Result<std::vector<json::Value>> Store::read_log(const Writer& writer) const {
    const std::string path = log_path(dir_, writer);
    if (!platform::exists(path)) {
        return std::vector<json::Value>{};
    }
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    std::vector<json::Value> lines;
    std::uint64_t parsed = 0;
    parse_lines(text.value(), 0, lines, parsed);
    return lines;
}

Result<Store::Logs> Store::logs() const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    return read_logs(kept.state, dir_, false);
}

Result<Store::Logs> Store::whole_logs() const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    return read_logs(kept.state, dir_, true);
}

std::shared_ptr<const ChangeLog> Store::cached_changes(std::uint64_t version) const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    return kept.state.changes_version == version ? kept.state.changes : nullptr;
}

std::shared_ptr<ChangeLog> Store::take_changes() const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    kept.state.changes_version = 0;
    return std::exchange(kept.state.changes, nullptr);
}

void Store::keep_changes(std::uint64_t version, std::shared_ptr<ChangeLog> changes) const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    kept.state.changes = std::move(changes);
    kept.state.changes_version = version;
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
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    return list_writers(kept.state, dir_);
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

// Brings what snapshot_count keeps up to date with the folder. Manifests are only ever written
// whole under a temporary name and renamed into place, which moves the folder's time, so the
// folder is listed again only when its time moved, and a manifest is read again only when its
// file's stamp differs from the one it was read at.
Result<void> refresh_snapshots(CacheState& state, const std::string& folder) {
    // The time is taken before the listing, so a change after it is never taken for older.
    const std::int64_t now = now_nanos();
    const std::optional<std::int64_t> modified = stat_folder(state.stats, folder);
    if (!modified) {
        state.snapshots.clear();
        state.snapshots_folder.reset();
        return {};
    }
    if (state.snapshots_folder.has_value() &&
        unchanged_since(state, *state.snapshots_folder, *modified, now)) {
        return {};
    }
    auto listing = platform::list_folder(folder);
    if (!listing) {
        if (!platform::exists(folder)) {
            state.snapshots.clear();
            state.snapshots_folder.reset();
            return {};
        }
        return listing.error();
    }
    ++state.stats.folders_listed;
    std::set<std::string> present;
    for (const platform::FolderListing::File& file : listing.value().files) {
        if (!file.name.ends_with(".json")) {
            continue;
        }
        const std::string path = join_path(folder, file.name);
        const std::optional<platform::FileStamp> stamp = stat_file(state.stats, path);
        if (!stamp) {
            continue;
        }
        const auto found = state.snapshots.find(file.name);
        if (found != state.snapshots.end() && found->second.stamp == *stamp) {
            present.insert(file.name);
            continue;
        }
        auto text = platform::read_file(path);
        if (!text) {
            if (!platform::exists(path)) {
                continue; // removed since it was listed
            }
            return text.error();
        }
        present.insert(file.name);
        ++state.stats.manifests_parsed;
        // Manifests are written whole, so one that isn't JSON isn't a snapshot of ours.
        state.snapshots.insert_or_assign(
            file.name, SnapshotCache{.stamp = *stamp, .valid = json::parse(text.value()).ok()});
    }
    for (auto it = state.snapshots.begin(); it != state.snapshots.end();) {
        it = present.contains(it->first) ? std::next(it) : state.snapshots.erase(it);
    }
    state.snapshots_folder = FolderSeen{.modified = *modified, .listed_at = now};
    return {};
}

} // namespace

Result<std::vector<json::Value>> Store::snapshots() const {
    const std::string folder = join_path(dir_, "snapshots");
    if (!platform::exists(folder)) {
        return std::vector<json::Value>{};
    }
    auto files = platform::list_files(folder, [](std::string_view) { return false; });
    if (!files) {
        return files.error();
    }
    struct Snapshot {
        std::string id;
        std::string time;
        json::Value manifest;
    };
    std::vector<Snapshot> found;
    for (const std::string& file : files.value()) {
        if (!file.ends_with(".json")) {
            continue;
        }
        auto text = platform::read_file(join_path(folder, file));
        if (!text) {
            return text.error();
        }
        auto parsed = json::parse(text.value());
        if (!parsed) {
            continue; // Manifests are written whole, so this one isn't a snapshot of ours.
        }
        Snapshot snapshot;
        snapshot.id = file.substr(0, file.size() - 5);
        snapshot.time = json::string_at(parsed.value(), "time");
        snapshot.manifest = std::move(parsed).value();
        found.push_back(std::move(snapshot));
    }
    std::ranges::sort(found, [](const Snapshot& a, const Snapshot& b) {
        if (a.time != b.time) {
            return a.time < b.time;
        }
        return a.id < b.id;
    });
    std::vector<json::Value> out;
    out.reserve(found.size());
    for (Snapshot& snapshot : found) {
        out.push_back(std::move(snapshot.manifest));
    }
    return out;
}

Result<std::size_t> Store::snapshot_count() const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    if (auto refreshed = refresh_snapshots(kept.state, join_path(dir_, "snapshots")); !refreshed) {
        return refreshed.error();
    }
    return static_cast<std::size_t>(std::ranges::count_if(
        kept.state.snapshots, [](const auto& entry) { return entry.second.valid; }));
}

namespace {

// The size of a file in a folder where files grow (under logs/): a log's is the size the last
// logs() stat'd, while no bytes() or append came since; anything else is stat'd.
std::uint64_t growing_file_size(CacheState& state, const std::string& relative,
                                const std::string& path, const std::string& file) {
    constexpr std::string_view kLogs = "logs/";
    constexpr std::string_view kExtension = ".jsonl";
    if (state.log_sizes_fresh && relative.size() > kLogs.size() && relative.starts_with(kLogs) &&
        file.size() > kExtension.size() && file.ends_with(kExtension)) {
        // relative is "logs/<machine>/", so the key is "<machine>/<session>".
        std::string key = relative.substr(kLogs.size());
        key += file.substr(0, file.size() - kExtension.size());
        if (const auto found = state.logs.find(key); found != state.logs.end()) {
            return found->second.stamp.size;
        }
    }
    const std::optional<platform::FileStamp> stamp = stat_file(state.stats, join_path(path, file));
    return stamp.has_value() ? stamp->size : 0;
}

// The size of one folder of the store and what is in it, listing it again only when its
// modification time moved or is too near the last listing to be trusted. Logs are the one place
// files grow without moving their folder's time, so their sizes are taken again every time.
std::uint64_t measure_folder(CacheState& state, std::map<std::string, FolderTotal>& next,
                             const std::string& dir, const std::string& relative, bool growing,
                             std::int64_t now) {
    const std::string path = relative.empty() ? dir : join_path(dir, relative);
    const std::optional<std::int64_t> modified = stat_folder(state.stats, path);
    if (!modified) {
        return 0;
    }
    FolderTotal total;
    bool fresh = false;
    if (auto old = state.folders.extract(relative); !old.empty()) {
        fresh = unchanged_since(state, old.mapped().seen, *modified, now);
        if (fresh) {
            total = std::move(old.mapped());
        }
    }
    if (!fresh) {
        auto listing = platform::list_folder(path);
        if (!listing) {
            return 0;
        }
        ++state.stats.folders_listed;
        total = FolderTotal{};
        total.seen = FolderSeen{.modified = *modified, .listed_at = now};
        total.folders = std::move(listing.value().folders);
        for (platform::FolderListing::File& file : listing.value().files) {
            total.bytes += file.size;
            if (growing) {
                total.files.push_back(std::move(file.name));
            }
        }
    } else if (growing) {
        total.bytes = 0;
        for (const std::string& file : total.files) {
            total.bytes += growing_file_size(state, relative, path, file);
        }
    }
    std::uint64_t sum = total.bytes;
    for (const std::string& folder : total.folders) {
        std::string child = relative;
        child += folder;
        child += '/';
        sum += measure_folder(state, next, dir, child, growing || child == "logs/", now);
    }
    next.emplace(relative, std::move(total));
    return sum;
}

} // namespace

std::uint64_t Store::bytes() const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    CacheState& state = kept.state;
    std::map<std::string, FolderTotal> next;
    // The time is taken before any listing, so a change after one is never taken for older.
    const std::uint64_t total = measure_folder(state, next, dir_, "", false, now_nanos());
    state.folders = std::move(next);
    state.log_sizes_fresh = false; // a later call stats the logs again
    return total;
}

Store::Stats Store::stats() const {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    return kept.state.stats;
}

void Store::set_cache_margin(std::int64_t milliseconds) {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    kept.state.margin_ns = std::max<std::int64_t>(milliseconds, 0) * kNanosPerMilli;
}

void Store::set_cache_lifetime(std::int64_t milliseconds) {
    Cache& kept = cache();
    const std::lock_guard lock(kept.mutex);
    kept.state.lifetime_ns = std::max<std::int64_t>(milliseconds, 0) * kNanosPerMilli;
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
