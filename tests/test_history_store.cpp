#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/log.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace json = slash::json;
namespace history = slash::history;
namespace platform = slash::platform;

namespace {

struct TempDir {
    std::string path;

    explicit TempDir(std::string name) : path(std::move(name)) {
        std::filesystem::remove_all(path);
        REQUIRE(platform::create_directories(path).ok());
    }
    ~TempDir() { std::filesystem::remove_all(path); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
};

history::Store open_store(const std::string& dir) {
    auto opened = history::Store::open(dir);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

// Bytes no compressor can shrink: a PCG32-style generator's high bytes.
std::string incompressible_bytes(std::size_t count) {
    std::string data(count, '\0');
    std::uint64_t state = 0x4D595DF4D0F33173ULL;
    for (char& c : data) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        c = static_cast<char>((state >> 56) & 0xFFU);
    }
    return data;
}

std::string compressible_bytes() {
    std::string data;
    const std::string row = R"({"id":"Player","health":100,"items":["sword","shield"]})"
                            "\n";
    while (data.size() < 100 * 1024) {
        data += row;
    }
    return data;
}

std::string object_path(const history::Store& store, const std::string& hash) {
    return store.dir() + "/objects/" + hash.substr(0, 2) + "/" + hash.substr(2);
}

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

// Past the file system's clock, so a change after it never has the time of one before it.
void tick() {
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
}

// The store's size by walking every file.
std::uint64_t walked_bytes(const std::string& dir) {
    auto files = platform::list_files(dir);
    REQUIRE(files.ok());
    std::uint64_t total = 0;
    for (const std::string& file : files.value()) {
        if (const auto stamp = platform::file_stamp(dir + "/" + file)) {
            total += stamp->size;
        }
    }
    return total;
}

std::string log_file(const std::string& dir, const history::Writer& writer) {
    return dir + "/logs/" + writer.machine + "/" + writer.session + ".jsonl";
}

std::vector<std::int64_t> numbers(const std::vector<json::Value>& lines) {
    std::vector<std::int64_t> out;
    for (const json::Value& line : lines) {
        const json::Value* n = line.find("n");
        REQUIRE(n != nullptr);
        out.push_back(n->as_int());
    }
    return out;
}

} // namespace

TEST_CASE("the store keeps each content once") {
    const TempDir root("history_store_once");
    history::Store store = open_store(root.path);
    CHECK(store.dir() == root.path);

    auto first = store.put("abc");
    REQUIRE(first.ok());
    CHECK(first.value() == slash::sha256_hex("abc"));
    CHECK(first.value().size() == 64);

    auto second = store.put("abc");
    REQUIRE(second.ok());
    CHECK(second.value() == first.value());

    auto files = platform::list_files(store.dir() + "/objects");
    REQUIRE(files.ok());
    CHECK(files.value().size() == 1);
    CHECK(files.value()[0] == first.value().substr(0, 2) + "/" + first.value().substr(2));

    CHECK(store.has(first.value()));
    CHECK_FALSE(store.has(slash::sha256_hex("other")));
    auto got = store.get(first.value());
    REQUIRE(got.ok());
    CHECK(got.value() == "abc");
}

TEST_CASE("an object over 64 KiB whose start doesn't shrink is kept raw") {
    const TempDir root("history_store_prefix");
    history::Store store = open_store(root.path);
    // The start decides: a whole deflate of a large file that won't shrink costs as much as the
    // file, so one whose first 64 KiB don't save a tenth is stored as it is.
    const std::string data = incompressible_bytes(64 * 1024) + std::string(1024 * 1024, '\0');
    auto hash = store.put(data);
    REQUIRE(hash.ok());
    auto stored = platform::read_file(object_path(store, hash.value()));
    REQUIRE(stored.ok());
    CHECK(stored.value().size() == data.size() + 1);
    CHECK(stored.value()[0] == '0');
    CHECK(store.get(hash.value()).value() == data);

    // One whose start shrinks is still compressed whole.
    const std::string rows = compressible_bytes() + incompressible_bytes(4096);
    auto compressed = store.put(rows);
    REQUIRE(compressed.ok());
    auto kept = platform::read_file(object_path(store, compressed.value()));
    REQUIRE(kept.ok());
    CHECK(kept.value()[0] == 'z');
    CHECK(store.get(compressed.value()).value() == rows);
}

TEST_CASE("objects read back byte for byte") {
    const TempDir root("history_store_bytes");
    history::Store store = open_store(root.path);

    std::string data("a\0b", 3);
    data.push_back(static_cast<char>(0xFF));
    data += "z";

    auto hash = store.put(data);
    REQUIRE(hash.ok());
    auto got = store.get(hash.value());
    REQUIRE(got.ok());
    CHECK(got.value() == data);
}

TEST_CASE("compressible objects take less room") {
    const TempDir root("history_store_compressed");
    history::Store store = open_store(root.path);

    std::string data;
    const std::string row = R"({"id":"Player","health":100,"items":["sword","shield"]})"
                            "\n";
    while (data.size() < 100 * 1024) {
        data += row;
    }

    auto hash = store.put(data);
    REQUIRE(hash.ok());
    const std::string path =
        store.dir() + "/objects/" + hash.value().substr(0, 2) + "/" + hash.value().substr(2);
    auto stored = platform::read_file(path);
    REQUIRE(stored.ok());
    CHECK(stored.value().size() < data.size() / 2);
    REQUIRE_FALSE(stored.value().empty());
    CHECK(stored.value()[0] == 'z');

    auto got = store.get(hash.value());
    REQUIRE(got.ok());
    CHECK(got.value() == data);
}

TEST_CASE("incompressible objects are kept as they are") {
    const TempDir root("history_store_identity");
    history::Store store = open_store(root.path);

    const std::string data = incompressible_bytes(64 * 1024);

    auto hash = store.put(data);
    REQUIRE(hash.ok());
    const std::string path =
        store.dir() + "/objects/" + hash.value().substr(0, 2) + "/" + hash.value().substr(2);
    auto stored = platform::read_file(path);
    REQUIRE(stored.ok());
    REQUIRE_FALSE(stored.value().empty());
    CHECK(stored.value()[0] == '0');
    CHECK(stored.value().size() == data.size() + 1);

    auto got = store.get(hash.value());
    REQUIRE(got.ok());
    CHECK(got.value() == data);
}

TEST_CASE("raw objects from before still read") {
    const TempDir root("history_store_raw");
    history::Store store = open_store(root.path);

    const std::string data = "an object written before compression";
    const std::string hash = slash::sha256_hex(data);
    REQUIRE(platform::create_directories(store.dir() + "/objects/" + hash.substr(0, 2)).ok());
    REQUIRE(platform::write_file(
                store.dir() + "/objects/" + hash.substr(0, 2) + "/" + hash.substr(2), "0" + data)
                .ok());

    auto got = store.get(hash);
    REQUIRE(got.ok());
    CHECK(got.value() == data);

    const std::string other = "an object with another codec";
    const std::string other_hash = slash::sha256_hex(other);
    REQUIRE(platform::create_directories(store.dir() + "/objects/" + other_hash.substr(0, 2)).ok());
    REQUIRE(platform::write_file(store.dir() + "/objects/" + other_hash.substr(0, 2) + "/" +
                                     other_hash.substr(2),
                                 "x" + other)
                .ok());
    auto failed = store.get(other_hash);
    REQUIRE_FALSE(failed.ok());
    CHECK(contains(failed.error().message, "codec"));
}

TEST_CASE("a damaged compressed object fails to read") {
    const TempDir root("history_store_damaged");
    history::Store store = open_store(root.path);

    const std::string data = compressible_bytes();
    auto hash = store.put(data);
    REQUIRE(hash.ok());
    const std::string path = object_path(store, hash.value());
    auto stored = platform::read_file(path);
    REQUIRE(stored.ok());
    REQUIRE(stored.value().size() > 8);
    REQUIRE(stored.value()[0] == 'z');

    std::string damaged = stored.value();
    for (const std::size_t at : {damaged.size() / 4, damaged.size() / 2, damaged.size() * 3 / 4}) {
        damaged[at] = static_cast<char>(static_cast<unsigned char>(damaged[at]) ^ 0xFFU);
    }
    REQUIRE(platform::write_file(path, damaged).ok());

    auto got = store.get(hash.value());
    REQUIRE_FALSE(got.ok());
}

TEST_CASE("a compressed object keeps its size and can't inflate past it") {
    const TempDir root("history_store_bomb");
    history::Store store = open_store(root.path);
    const std::string data = compressible_bytes();
    auto hash = store.put(data);
    REQUIRE(hash.ok());
    const std::string path = object_path(store, hash.value());
    auto stored = platform::read_file(path);
    REQUIRE(stored.ok());
    REQUIRE(stored.value().size() > 9);
    REQUIRE(stored.value()[0] == 'z');
    std::uint64_t size = 0;
    for (std::size_t byte = 0; byte < 8; ++byte) {
        size |= static_cast<std::uint64_t>(static_cast<unsigned char>(stored.value()[1 + byte]))
                << (8 * byte);
    }
    CHECK(size == data.size());

    // A declared size smaller than the stream inflates to: refused, not grown.
    std::string smaller = stored.value();
    smaller[1] = static_cast<char>(static_cast<unsigned char>(smaller[1]) ^ 0x01U);
    smaller[2] = static_cast<char>(0);
    REQUIRE(platform::write_file(path, smaller).ok());
    CHECK_FALSE(store.get(hash.value()).ok());

    // A declared size past the limit: refused before inflating anything.
    std::string huge = stored.value();
    for (std::size_t byte = 1; byte <= 8; ++byte) {
        huge[byte] = static_cast<char>(0xFF);
    }
    REQUIRE(platform::write_file(path, huge).ok());
    CHECK_FALSE(store.get(hash.value()).ok());

    // A stream cut short.
    REQUIRE(platform::write_file(path, stored.value().substr(0, stored.value().size() / 2)).ok());
    CHECK_FALSE(store.get(hash.value()).ok());

    // Only the header.
    REQUIRE(platform::write_file(path, stored.value().substr(0, 5)).ok());
    CHECK_FALSE(store.get(hash.value()).ok());
}

TEST_CASE("an object whose bytes don't match its name fails to read, whatever its codec") {
    const TempDir root("history_store_mismatch");
    history::Store store = open_store(root.path);
    auto raw = store.put("a raw object");
    REQUIRE(raw.ok());
    REQUIRE(platform::write_file(object_path(store, raw.value()), "0a raw objecT").ok());
    auto got = store.get(raw.value());
    REQUIRE_FALSE(got.ok());
    CHECK(contains(got.error().message, "does not match"));

    // A good compressed object of other bytes under this name.
    const std::string data = compressible_bytes();
    auto compressed = store.put(data);
    REQUIRE(compressed.ok());
    auto stream = platform::read_file(object_path(store, compressed.value()));
    REQUIRE(stream.ok());
    REQUIRE(stream.value()[0] == 'z');
    const std::string name = slash::sha256_hex("something else");
    REQUIRE(platform::create_directories(store.dir() + "/objects/" + name.substr(0, 2)).ok());
    REQUIRE(platform::write_file(object_path(store, name), stream.value()).ok());
    got = store.get(name);
    REQUIRE_FALSE(got.ok());
    CHECK(contains(got.error().message, "does not match"));
}

TEST_CASE("an empty object is kept raw and an object put again keeps its codec") {
    const TempDir root("history_store_empty");
    history::Store store = open_store(root.path);
    auto empty = store.put("");
    REQUIRE(empty.ok());
    auto stored = platform::read_file(object_path(store, empty.value()));
    REQUIRE(stored.ok());
    CHECK(stored.value() == "0");
    auto got = store.get(empty.value());
    REQUIRE(got.ok());
    CHECK(got.value().empty());

    // An object already kept raw (as before compression) stays as it is when put again.
    const std::string data = compressible_bytes();
    const std::string hash = slash::sha256_hex(data);
    REQUIRE(platform::create_directories(store.dir() + "/objects/" + hash.substr(0, 2)).ok());
    REQUIRE(platform::write_file(object_path(store, hash), "0" + data).ok());
    auto again = store.put(data);
    REQUIRE(again.ok());
    CHECK(again.value() == hash);
    stored = platform::read_file(object_path(store, hash));
    REQUIRE(stored.ok());
    CHECK(stored.value()[0] == '0');
}

TEST_CASE("a cut-off last log line is skipped and the next append starts fresh") {
    const TempDir root("history_store_torn");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};

    REQUIRE(platform::create_directories(root.path + "/logs/m1").ok());
    REQUIRE(platform::write_file(root.path + "/logs/m1/s1.jsonl", R"({"n":1}
{"n":2)")
                .ok());

    auto before = store.read_log(writer);
    REQUIRE(before.ok());
    REQUIRE(before.value().size() == 1);
    CHECK(before.value()[0]["n"] == 1);

    auto appended = store.append(writer, parse(R"({"n":3})"));
    REQUIRE(appended.ok());

    auto after = store.read_log(writer);
    REQUIRE(after.ok());
    REQUIRE(after.value().size() == 2);
    CHECK(after.value()[0]["n"] == 1);
    CHECK(after.value()[1]["n"] == 3);
}

TEST_CASE("last_n reads a writer's last numbered entry from the end of its log") {
    const TempDir root("history_store_last_n");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};

    auto none = store.last_n(writer);
    REQUIRE(none.ok());
    CHECK_FALSE(none.value().has_value());

    REQUIRE(platform::create_directories(root.path + "/logs/m1").ok());
    // Labels and dropped records carry no "n"; a cut-off last line is skipped.
    REQUIRE(platform::write_file(root.path + "/logs/m1/s1.jsonl",
                                 R"({"n":1,"command":"a"}
{"n":2,"command":"b"}
{"label":"named","change":1}
{"dropped":{"world":1}}
{"n":3,"comm)")
                .ok());
    auto last = store.last_n(writer);
    REQUIRE(last.ok());
    REQUIRE(last.value().has_value());
    CHECK(*last.value() == 2);
}

TEST_CASE("last_n reads past lines longer than its first window") {
    const TempDir root("history_store_last_n_long");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};
    // An entry far longer than 4 KiB, then a label: the reader widens its window to reach the
    // entry's start rather than trusting a line it only saw the end of.
    json::Object big;
    big["n"] = 7;
    big["params"] = std::string(20000, 'x');
    REQUIRE(store.append(writer, json::Value(std::move(big))).ok());
    REQUIRE(store.append(writer, parse(R"({"label":"after","change":7})")).ok());
    auto last = store.last_n(writer);
    REQUIRE(last.ok());
    REQUIRE(last.value().has_value());
    CHECK(*last.value() == 7);
}

TEST_CASE("each writer has its own log") {
    const TempDir root("history_store_writers");
    history::Store store = open_store(root.path);
    const history::Writer first{"m1", "s1"};
    const history::Writer second{"m2", "s2"};
    CHECK(first.key() == "m1/s1");

    REQUIRE(store.append(first, parse(R"({"who":"first"})")).ok());
    REQUIRE(store.append(second, parse(R"({"who":"second"})")).ok());

    auto writers = store.writers();
    REQUIRE(writers.ok());
    CHECK(writers.value() == std::vector<history::Writer>{first, second});

    auto first_lines = store.read_log(first);
    REQUIRE(first_lines.ok());
    REQUIRE(first_lines.value().size() == 1);
    CHECK(first_lines.value()[0]["who"] == "first");

    auto second_lines = store.read_log(second);
    REQUIRE(second_lines.ok());
    REQUIRE(second_lines.value().size() == 1);
    CHECK(second_lines.value()[0]["who"] == "second");
}

TEST_CASE("a store of another format is refused") {
    const TempDir root("history_store_format");
    REQUIRE(platform::write_file(root.path + "/format.json", R"({"format": 2})").ok());

    auto opened = history::Store::open(root.path);
    REQUIRE_FALSE(opened.ok());
    CHECK(contains(opened.error().message, "format"));
    CHECK(contains(opened.error().message, "2"));
}

TEST_CASE("the machine ID is made once and kept") {
    const TempDir root("history_store_machine");

    auto first = history::machine_id(root.path);
    REQUIRE(first.ok());
    const std::string& id = first.value();
    REQUIRE(id.size() == 16);
    for (const char c : id) {
        CHECK((std::isdigit(static_cast<unsigned char>(c)) != 0 || (c >= 'a' && c <= 'f')));
    }

    auto second = history::machine_id(root.path);
    REQUIRE(second.ok());
    CHECK(second.value() == id);

    auto text = platform::read_file(root.path + "/machine.json");
    REQUIRE(text.ok());
    auto document = parse(text.value());
    CHECK(document["machine"] == id);
}

TEST_CASE("an existing machine ID is read from a folder that can't be written") {
#if !defined(_WIN32)
    const TempDir root("history_store_machine_read_only");
    auto made = history::machine_id(root.path);
    REQUIRE(made.ok());
    // Put back before the folder is removed, whatever the checks do.
    struct Writable {
        std::string path;
        ~Writable() {
            std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                                         std::filesystem::perm_options::replace);
        }
    } const writable{root.path};
    // As a sandbox that lets nothing under the folder open for writing.
    std::filesystem::remove(root.path + "/machine.lock");
    std::filesystem::permissions(root.path + "/machine.json", std::filesystem::perms::owner_read,
                                 std::filesystem::perm_options::replace);
    std::filesystem::permissions(
        root.path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
        std::filesystem::perm_options::replace);
    // Where permissions don't hold (a root user), there is nothing to test.
    if (platform::write_file(root.path + "/probe", "x").ok()) {
        return;
    }
    auto again = history::machine_id(root.path);
    REQUIRE_MESSAGE(again.ok(), (again.ok() ? std::string() : again.error().message));
    CHECK(again.value() == made.value());
#endif
}

TEST_CASE("a store's log keeps whole lines across many appends") {
    const TempDir root("history_store_appends");
    const history::Writer writer{"m1", "s1"};
    {
        history::Store store = open_store(root.path);
        REQUIRE(store.append(writer, parse(R"({"n":1})")).ok());
        REQUIRE(store.append(writer, parse(R"({"n":2})")).ok());
    }
    // A second store (a later session) finds the log ending cleanly and adds no blank line.
    history::Store store = open_store(root.path);
    REQUIRE(store.append(writer, parse(R"({"n":3})")).ok());
    auto text = platform::read_file(root.path + "/logs/m1/s1.jsonl");
    REQUIRE(text.ok());
    CHECK(text.value() == "{\"n\":1}\n{\"n\":2}\n{\"n\":3}\n");
}

TEST_CASE("snapshots come back oldest first and the store counts its bytes") {
    const TempDir root("history_store_snapshots");
    history::Store store = open_store(root.path);
    const std::uint64_t empty = store.bytes();
    CHECK(empty > 0); // format.json

    REQUIRE(store.put_snapshot("b", parse(R"({"id":"b","time":"2026-12-16T10:00:00.000Z"})")).ok());
    REQUIRE(store.put_snapshot("a", parse(R"({"id":"a","time":"2026-12-16T11:00:00.000Z"})")).ok());
    REQUIRE(store.put_snapshot("c", parse(R"({"id":"c","time":"2026-12-16T10:00:00.000Z"})")).ok());
    auto snapshots = store.snapshots();
    REQUIRE(snapshots.ok());
    REQUIRE(snapshots.value().size() == 3);
    CHECK(snapshots.value()[0]["id"] == "b");
    CHECK(snapshots.value()[1]["id"] == "c");
    CHECK(snapshots.value()[2]["id"] == "a");

    // Incompressible, so the object keeps its raw bytes and the size grows by them and the codec.
    const std::string data = incompressible_bytes(1000);
    auto hash = store.put(data);
    REQUIRE(hash.ok());
    CHECK(store.bytes() > empty + 1000);
}

TEST_CASE("a log read twice with nothing new reads and parses nothing the second time") {
    const TempDir root("history_store_cached_log");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};
    for (int n = 1; n <= 5; ++n) {
        REQUIRE(store.append(writer, parse("{\"n\":" + std::to_string(n) + "}")).ok());
    }
    auto first = store.read_log(writer);
    REQUIRE(first.ok());
    CHECK(numbers(first.value()) == std::vector<std::int64_t>{1, 2, 3, 4, 5});
    const history::Store::Stats after_first = store.stats();
    CHECK(after_first.lines_parsed == 5);
    CHECK(after_first.bytes_read == 5 * 8); // {"n":1} and its newline, five times

    auto second = store.read_log(writer);
    REQUIRE(second.ok());
    CHECK(numbers(second.value()) == numbers(first.value()));
    auto logs = store.logs();
    REQUIRE(logs.ok());
    REQUIRE(logs.value().writers.size() == 1);
    CHECK(logs.value().writers[0].lines->size() == 5);
    const history::Store::Stats after_second = store.stats();
    CHECK(after_second.lines_parsed == after_first.lines_parsed);
    CHECK(after_second.bytes_read == after_first.bytes_read);
}

TEST_CASE("lines another store appends, and a new writer's log, show on the next read") {
    const TempDir root("history_store_cached_appends");
    history::Store reader = open_store(root.path);
    history::Store other = open_store(root.path);
    const history::Writer first{"m1", "s1"};
    const history::Writer second{"m2", "s2"};
    REQUIRE(other.append(first, parse(R"({"n":1})")).ok());

    auto before = reader.logs();
    REQUIRE(before.ok());
    REQUIRE(before.value().writers.size() == 1);
    const std::uint64_t version = before.value().version;
    const std::shared_ptr<const std::vector<json::Value>> held = before.value().writers[0].lines;
    CHECK(reader.stats().lines_parsed == 1);

    // Nothing new: the same version, and no line parsed.
    auto unchanged = reader.logs();
    REQUIRE(unchanged.ok());
    CHECK(unchanged.value().version == version);
    CHECK(reader.stats().lines_parsed == 1);

    REQUIRE(other.append(first, parse(R"({"n":2})")).ok());
    REQUIRE(other.append(first, parse(R"({"n":3})")).ok());
    auto grown = reader.read_log(first);
    REQUIRE(grown.ok());
    CHECK(numbers(grown.value()) == std::vector<std::int64_t>{1, 2, 3});
    CHECK(reader.stats().lines_parsed == 3); // one per appended line
    // What was handed out before the log grew is as it was.
    CHECK(held->size() == 1);

    REQUIRE(other.append(second, parse(R"({"n":10})")).ok());
    auto both = reader.logs();
    REQUIRE(both.ok());
    CHECK(both.value().version > version);
    REQUIRE(both.value().writers.size() == 2);
    CHECK(both.value().writers[0].writer == first);
    CHECK(both.value().writers[0].lines->size() == 3);
    CHECK(both.value().writers[1].writer == second);
    CHECK(numbers(*both.value().writers[1].lines) == std::vector<std::int64_t>{10});
    CHECK(reader.stats().lines_parsed == 4);
}

TEST_CASE("a last log line without its newline shows once it is finished") {
    const TempDir root("history_store_cached_partial");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};
    const std::string path = log_file(root.path, writer);
    REQUIRE(platform::create_directories(root.path + "/logs/m1").ok());
    REQUIRE(platform::write_file(path, "{\"n\":1}\n{\"n\":2").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{1});
    CHECK(store.stats().lines_parsed == 1);

    REQUIRE(platform::append_file(path, "2}").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{1});
    CHECK(store.stats().lines_parsed == 1); // still not whole

    REQUIRE(platform::append_file(path, "\n{\"n\":3}\n").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{1, 22, 3});
    CHECK(store.stats().lines_parsed == 3);
}

TEST_CASE("a log that was rewritten is read whole again") {
    const TempDir root("history_store_cached_rewrite");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};
    const std::string path = log_file(root.path, writer);
    REQUIRE(platform::create_directories(root.path + "/logs/m1").ok());
    REQUIRE(platform::write_file(path, "{\"n\":1}\n{\"n\":2}\n{\"n\":3}\n").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{1, 2, 3});
    CHECK(store.stats().lines_parsed == 3);

    // Shorter.
    tick();
    REQUIRE(platform::write_file(path, "{\"n\":7}\n").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{7});
    CHECK(store.stats().lines_parsed == 4);

    // The same size with other bytes, at a later time.
    tick();
    REQUIRE(platform::write_file(path, "{\"n\":8}\n").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{8});
    CHECK(store.stats().lines_parsed == 5);

    // Longer, but not what was read plus more.
    tick();
    REQUIRE(platform::write_file(path, "{\"n\":9}\n{\"n\":10}\n{\"n\":11}\n").ok());
    CHECK(numbers(store.read_log(writer).value()) == std::vector<std::int64_t>{9, 10, 11});
    CHECK(store.stats().lines_parsed == 8);

    // Removed.
    REQUIRE(platform::remove_file(path).ok());
    CHECK(store.read_log(writer).value().empty());
    auto logs = store.logs();
    REQUIRE(logs.ok());
    CHECK(logs.value().writers.empty());
}

TEST_CASE("read_change_log hands out the same changes until a log changes") {
    const TempDir root("history_store_cached_changes");
    history::Store store = open_store(root.path);
    const history::Writer writer{"m1", "s1"};
    const std::string id1 = slash::sha256_hex("one");
    const std::string id2 = slash::sha256_hex("two");
    REQUIRE(store
                .append(writer,
                        parse(R"({"id":")" + id1 + R"(","change":1,"time":"t1","command":"a"})"))
                .ok());
    auto first = history::read_change_log(store);
    REQUIRE(first.ok());
    CHECK(first.value()->changes.size() == 1);
    CHECK(first.value()->entry_count == 1);
    CHECK(first.value()->writers.size() == 1);
    CHECK(first.value()->ids.of(id1) == id1.substr(0, 8));
    const std::uint64_t parsed = store.stats().lines_parsed;

    auto again = history::read_change_log(store);
    REQUIRE(again.ok());
    CHECK(again.value().get() == first.value().get());
    CHECK(store.stats().lines_parsed == parsed);

    REQUIRE(store
                .append(writer,
                        parse(R"({"id":")" + id2 + R"(","change":2,"time":"t2","command":"b"})"))
                .ok());
    auto grown = history::read_change_log(store);
    REQUIRE(grown.ok());
    CHECK(grown.value().get() != first.value().get());
    CHECK(grown.value()->changes.size() == 2);
    CHECK(store.stats().lines_parsed == parsed + 1);
    // What the first call returned is as it was.
    CHECK(first.value()->changes.size() == 1);
    auto copy = history::read_changes(store);
    REQUIRE(copy.ok());
    CHECK(copy.value().size() == 2);
}

TEST_CASE("bytes lists only the folders whose time moved") {
    const TempDir root("history_store_cached_bytes");
    history::Store store = open_store(root.path);
    history::Store other = open_store(root.path);
    store.set_cache_margin(0);
    const history::Writer writer{"m1", "s1"};

    REQUIRE(store.put("first").ok());
    REQUIRE(store.append(writer, parse(R"({"n":1})")).ok());
    tick();
    CHECK(store.bytes() == walked_bytes(root.path));
    const std::uint64_t listed = store.stats().folders_listed;
    CHECK(listed >= 4); // the store, objects, an object folder, logs, a machine's logs, snapshots

    // Nothing written: no folder is listed again.
    CHECK(store.bytes() == walked_bytes(root.path));
    CHECK(store.stats().folders_listed == listed);

    // This store's own write, in a new object folder.
    REQUIRE(store.put("second").ok());
    tick();
    CHECK(store.bytes() == walked_bytes(root.path));
    CHECK(store.stats().folders_listed > listed);
    CHECK(store.stats().folders_listed <= listed + 2);

    // Another store's object in a new folder, and in an existing one.
    const std::string known = slash::sha256_hex("first").substr(0, 2);
    std::string same_folder;
    for (int i = 0; same_folder.empty(); ++i) {
        const std::string candidate = "same folder " + std::to_string(i);
        if (slash::sha256_hex(candidate).substr(0, 2) == known) {
            same_folder = candidate;
        }
    }
    for (const std::string& content : {std::string("third"), same_folder}) {
        const std::uint64_t before = store.stats().folders_listed;
        REQUIRE(other.put(content).ok());
        tick();
        CHECK(store.bytes() == walked_bytes(root.path));
        CHECK(store.stats().folders_listed > before);
        CHECK(store.stats().folders_listed <= before + 2);
    }

    // A snapshot, a log append (which moves no folder's time) and an object's removal.
    REQUIRE(other.put_snapshot("snap", parse(R"({"id":"snap","time":"2026-12-17T10:00:00.000Z"})"))
                .ok());
    tick();
    CHECK(store.bytes() == walked_bytes(root.path));
    REQUIRE(
        other.append(writer, parse(R"({"n":2,"padding":"xxxxxxxxxxxxxxxxxxxxxxxxxxxx"})")).ok());
    tick();
    const std::uint64_t before_append = store.stats().folders_listed;
    CHECK(store.bytes() == walked_bytes(root.path));
    CHECK(store.stats().folders_listed == before_append);
    auto removed = platform::remove_file(store.dir() + "/objects/" + known + "/" +
                                         slash::sha256_hex("first").substr(2));
    REQUIRE(removed.ok());
    tick();
    CHECK(store.bytes() == walked_bytes(root.path));
}

TEST_CASE("bytes is right after writes made within the file system's clock") {
    const TempDir root("history_store_racy_bytes");
    history::Store store = open_store(root.path);
    history::Store other = open_store(root.path);
    const history::Writer writer{"m1", "s1"};
    // No waiting between a listing and the change after it: a folder listed a moment ago is
    // listed again, since its time may not tell.
    for (int i = 0; i < 30; ++i) {
        CHECK(store.bytes() == walked_bytes(root.path));
        REQUIRE(other.put("object " + std::to_string(i)).ok());
        CHECK(store.bytes() == walked_bytes(root.path));
        REQUIRE(other.append(writer, parse("{\"n\":" + std::to_string(i) + "}")).ok());
    }
    CHECK(store.bytes() == walked_bytes(root.path));
}

TEST_CASE("snapshots are parsed again only when their file changed") {
    const TempDir root("history_store_cached_snapshots");
    history::Store store = open_store(root.path);
    history::Store other = open_store(root.path);
    REQUIRE(store.put_snapshot("a", parse(R"({"id":"a","time":"2026-12-17T10:00:00.000Z"})")).ok());
    REQUIRE(store.put_snapshot("b", parse(R"({"id":"b","time":"2026-12-17T09:00:00.000Z"})")).ok());
    REQUIRE(platform::write_file(root.path + "/snapshots/junk.json", "not json").ok());
    auto listed = store.snapshots();
    REQUIRE(listed.ok());
    REQUIRE(listed.value().size() == 2);
    CHECK(listed.value()[0]["id"] == "b");
    CHECK(store.snapshot_count().value() == 2);
    CHECK(store.stats().manifests_parsed == 3);

    CHECK(store.snapshots().value().size() == 2);
    CHECK(store.snapshot_count().value() == 2);
    CHECK(store.stats().manifests_parsed == 3);

    // Another store adds one and replaces another.
    tick();
    REQUIRE(other.put_snapshot("c", parse(R"({"id":"c","time":"2026-12-17T08:00:00.000Z"})")).ok());
    REQUIRE(
        other
            .put_snapshot("a", parse(R"({"id":"a","time":"2026-12-17T07:00:00.000Z","more":true})"))
            .ok());
    auto changed = store.snapshots();
    REQUIRE(changed.ok());
    REQUIRE(changed.value().size() == 3);
    CHECK(changed.value()[0]["id"] == "a");
    CHECK(changed.value()[1]["id"] == "c");
    CHECK(changed.value()[2]["id"] == "b");
    CHECK(store.stats().manifests_parsed == 5);
    REQUIRE(platform::remove_file(root.path + "/snapshots/c.json").ok());
    CHECK(store.snapshot_count().value() == 2);
}

namespace {

// Everything a ChangeLog says, as text, to compare two of them.
std::string describe(const history::ChangeLog& log) {
    std::string text;
    for (const history::Change& change : log.changes) {
        text += change.writer.key() + " #" + std::to_string(change.number) + " \"" + change.label +
                "\"\n";
        for (const history::Entry& entry : change.entries) {
            text += "  " + entry.id + " " + entry.writer.key() + " " +
                    json::write(entry.line, json::Style::Compact) + "\n";
        }
    }
    for (const history::Writer& writer : log.writers) {
        text += "writer " + writer.key() + "\n";
    }
    text += "entries " + std::to_string(log.entry_count) + "\n";
    for (const history::Change& change : log.changes) {
        for (const history::Entry& entry : change.entries) {
            text += log.ids.of(entry.id) + "\n";
        }
    }
    text += "ids " + std::to_string(log.ids.starting_with("").size()) + "\n";
    return text;
}

} // namespace

TEST_CASE("a change log gone on from the last one equals one made whole") {
    const TempDir root("history_store_incremental_changes");
    history::Store store = open_store(root.path);
    history::Store appender = open_store(root.path);
    const std::vector<history::Writer> writers = {{"m1", "s1"}, {"m1", "s2"}, {"m2", "s3"}};
    std::uint64_t state = 12345;
    const auto next = [&state](std::uint64_t below) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return (state >> 33) % below;
    };
    int counter = 0;
    std::shared_ptr<const history::ChangeLog> held;
    std::string held_text;
    // With nobody holding the last changes, a call with new lines goes on in them.
    const history::ChangeLog* last = nullptr;
    std::string last_text;
    int gone_on_in_place = 0;
    for (int round = 0; round < 60; ++round) {
        const std::uint64_t lines = next(5);
        for (std::uint64_t k = 0; k < lines; ++k) {
            const history::Writer& writer = writers[next(writers.size())];
            json::Object line;
            const std::uint64_t kind = next(8);
            if (kind < 5) {
                line["id"] = slash::sha256_hex("entry " + std::to_string(counter++));
                line["change"] = static_cast<std::int64_t>(1 + next(6));
                // Few times, so entries of different writers and changes tie.
                line["time"] = "2026-12-17T10:00:0" + std::to_string(next(4)) + ".000Z";
                line["command"] = "command " + std::to_string(next(3));
            } else if (kind == 5 || kind == 6) {
                line["label"] = json::Object{{"change", static_cast<std::int64_t>(1 + next(8))},
                                             {"text", "label " + std::to_string(counter++)}};
            } else {
                line["note"] = "neither an entry nor a label"; // and an entry with no ID
                line["change"] = 3;
            }
            REQUIRE(appender.append(writer, json::Value(std::move(line))).ok());
        }
        if (round == 25 || round == 45) {
            // A log rewritten, so the changes are made again.
            const std::string path = log_file(root.path, writers[1]);
            auto text = platform::read_file(path);
            REQUIRE(text.ok());
            tick();
            REQUIRE(
                platform::write_file(path, text.value().substr(0, text.value().size() / 2)).ok());
        }
        auto gone_on = history::read_change_log(store);
        REQUIRE(gone_on.ok());
        history::Store fresh = open_store(root.path);
        auto whole = history::read_change_log(fresh);
        REQUIRE(whole.ok());
        const std::string text = describe(*gone_on.value());
        REQUIRE(text == describe(*whole.value()));
        if (held != nullptr) {
            CHECK(describe(*held) == held_text); // what was handed out earlier hasn't changed
        }
        if (gone_on.value().get() == last && text != last_text) {
            ++gone_on_in_place;
        }
        last = gone_on.value().get();
        last_text = text;
        if (round % 3 == 0) {
            held = gone_on.value();
            held_text = text;
        } else {
            held = nullptr;
        }
    }
    CHECK(gone_on_in_place >= 8);
}
