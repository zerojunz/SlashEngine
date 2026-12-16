#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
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
