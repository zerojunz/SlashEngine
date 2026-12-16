#include "slash/history/store.hpp"

#include "object_zlib.h"
#include "paths.hpp"

#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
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

Result<std::vector<json::Value>> Store::read_log(const Writer& writer) const {
    const std::string path =
        join_path(join_path(dir_, "logs/" + writer.machine), writer.session + ".jsonl");
    if (!platform::exists(path)) {
        return std::vector<json::Value>{};
    }
    auto text = platform::read_file(path);
    if (!text) {
        return text.error();
    }
    const std::string& data = text.value();
    std::vector<json::Value> lines;
    std::size_t start = 0;
    while (start < data.size()) {
        const std::size_t end = data.find('\n', start);
        if (end == std::string::npos) {
            break; // A last line still being written, without its newline.
        }
        const std::string_view line(data.data() + start, end - start);
        auto parsed = json::parse(line);
        // A line that isn't JSON is one cut off before the append that healed it; skipped quietly,
        // since every read meets it again.
        if (parsed) {
            lines.push_back(std::move(parsed).value());
        }
        start = end + 1;
    }
    return lines;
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

std::uint64_t Store::bytes() const {
    if (!platform::exists(dir_)) {
        return 0;
    }
    auto files = platform::list_files(dir_);
    if (!files) {
        return 0;
    }
    std::uint64_t total = 0;
    for (const std::string& file : files.value()) {
        if (const auto stamp = platform::file_stamp(join_path(dir_, file))) {
            total += stamp->size;
        }
    }
    return total;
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
