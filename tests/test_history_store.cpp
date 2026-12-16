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

    auto hash = store.put(std::string(1000, 'x'));
    REQUIRE(hash.ok());
    CHECK(store.bytes() > empty + 1000);
}
