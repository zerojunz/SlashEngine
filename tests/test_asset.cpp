#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <entt/entity/registry.hpp>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace asset = slash::asset;
namespace json = slash::json;

namespace {

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t, std::less<>> edits;

    void write(const std::string& path, std::string text) {
        files[path] = std::move(text);
        ++edits[path];
    }

    asset::FileSource source() {
        return {
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return slash::make_error(slash::ErrorCode::NotFound, "no such file");
                }
                return it->second;
            },
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                return asset::FileStamp{.modified = edits.find(path)->second,
                                        .size = it->second.size()};
            },
        };
    }
};

}

TEST_CASE("assets load once and are shared by every handle") {
    MemoryFiles files;
    files.write("data/tuning.json", R"({"speed": 3})");
    files.write("data/names.csv", "id,name\n1,Ada\n");
    asset::Assets assets(files.source());

    auto tuning = assets.load<json::Value>("data/tuning.json");
    REQUIRE(tuning.ok());
    CHECK(tuning.value()->find("speed")->as_int() == 3);
    CHECK(tuning.value().version() == 1);
    auto again = assets.load<json::Value>("data/tuning.json");
    REQUIRE(again.ok());
    CHECK(again.value().get() == tuning.value().get());
    auto names = assets.load<std::string>("data/names.csv");
    REQUIRE(names.ok());
    CHECK(*names.value() == "id,name\n1,Ada\n");

    const auto list = assets.list();
    REQUIRE(list.size() == 2);
    CHECK(list[0].path == "data/names.csv");
    CHECK(list[0].type == "text");
    CHECK(list[0].refs == 1);
    CHECK(list[1].path == "data/tuning.json");
    CHECK(list[1].refs == 2);

    names = asset::Handle<std::string>();
    CHECK(assets.poll().empty());
    CHECK(assets.list().size() == 1);
}

TEST_CASE("asset errors say what is wrong") {
    MemoryFiles files;
    files.write("bad.json", "{");
    files.write("ok.json", "{}");
    asset::Assets assets(files.source());
    const auto message = [](const auto& result) { return result.error().message; };

    CHECK(message(assets.load<json::Value>("missing.json")).find("could not be read") !=
          std::string::npos);
    CHECK(message(assets.load<json::Value>("bad.json")).find("did not load") != std::string::npos);
    CHECK(message(assets.load<json::Value>("art/hero.png")).find("no asset type loads") !=
          std::string::npos);
    CHECK(message(assets.load<std::string>("ok.json")) ==
          "\"ok.json\" is a json asset, not the type asked for");
    CHECK(message(assets.load<json::Value>("../ok.json")).find("relative to the project") !=
          std::string::npos);
    CHECK_FALSE(assets.load<json::Value>("/ok.json").ok());
}

TEST_CASE("poll reloads changed assets and keeps the last good version on failure") {
    MemoryFiles files;
    files.write("data/tuning.json", R"({"speed": 3})");
    files.write("prefabs/enemy.prefab.json", "{}");
    asset::Assets assets(files.source());
    auto tuning = assets.load<json::Value>("data/tuning.json").value();
    const auto old_version = tuning.share();
    REQUIRE(assets.read("prefabs/enemy.prefab.json", "prefab").ok());
    CHECK(assets.poll().empty());

    files.write("data/tuning.json", R"({"speed": 5})");
    auto changes = assets.poll();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].path == "data/tuning.json");
    CHECK(changes[0].version == 2);
    CHECK(changes[0].error.empty());
    CHECK(tuning->find("speed")->as_int() == 5);
    CHECK(tuning.version() == 2);
    CHECK(old_version->find("speed")->as_int() == 3);

    files.write("data/tuning.json", "{oops");
    files.write("prefabs/enemy.prefab.json", R"({"format": 1})");
    changes = assets.poll();
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].path == "data/tuning.json");
    CHECK(changes[0].error.find("expected") != std::string::npos);
    CHECK(tuning->find("speed")->as_int() == 5);
    CHECK(changes[1].path == "prefabs/enemy.prefab.json");
    CHECK(changes[1].type == "prefab");
    CHECK(changes[1].version == 2);

    files.write("prefabs/enemy.prefab.json", R"({"format": 1, "components": {}})");
    REQUIRE(assets.read("prefabs/enemy.prefab.json", "prefab").ok());
    REQUIRE(assets.poll().size() == 1);

    files.files.erase("data/tuning.json");
    changes = assets.poll();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].error == "the file is missing");
    CHECK(tuning->find("speed")->as_int() == 5);
}

TEST_CASE("mark_changed reloads a file whose stamp stayed the same") {
    MemoryFiles files;
    files.write("data/tuning.json", R"({"speed": 3})");
    files.write("prefabs/enemy.prefab.json", "{}");
    asset::Assets assets(files.source());
    auto tuning = assets.load<json::Value>("data/tuning.json").value();
    REQUIRE(assets.read("prefabs/enemy.prefab.json", "prefab").ok());

    files.files["data/tuning.json"] = R"({"speed": 5})";
    files.files["prefabs/enemy.prefab.json"] = "[]";
    CHECK(assets.poll().empty());
    assets.mark_changed("data/tuning.json");
    assets.mark_changed("prefabs/enemy.prefab.json");
    assets.mark_changed("data/unloaded.json");
    const auto changes = assets.poll();
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].path == "data/tuning.json");
    CHECK(changes[0].version == 2);
    CHECK(tuning->find("speed")->as_int() == 5);
    CHECK(changes[1].path == "prefabs/enemy.prefab.json");
    CHECK(changes[1].version == 2);
    CHECK(assets.poll().empty());
}

TEST_CASE("games add their own asset types") {
    MemoryFiles files;
    files.write("levels/one.level", "3");
    asset::Assets assets(files.source());
    assets.add_type<int>("level", {".level"}, [](std::string_view text, std::string_view /*path*/) {
        return slash::Result<int>(static_cast<int>(text.size()) + 2);
    });
    auto level = assets.load<int>("levels/one.level");
    REQUIRE(level.ok());
    CHECK(*level.value() == 3);
}

TEST_CASE("registering an asset type again replaces it") {
    MemoryFiles files;
    files.write("levels/one.level", "3");
    asset::Assets assets(files.source());
    assets.add_type<int>(
        "level", {".level"},
        [](std::string_view /*text*/, std::string_view /*path*/) { return slash::Result<int>(1); });
    assets.add_type<int>(
        "level", {".level"},
        [](std::string_view /*text*/, std::string_view /*path*/) { return slash::Result<int>(2); });
    auto level = assets.load<int>("levels/one.level");
    REQUIRE(level.ok());
    CHECK(*level.value() == 2);
}

TEST_CASE("an asset reloads when a file it read as it loaded changes") {
    MemoryFiles files;
    files.write("levels/one.level", "parts/a.txt parts/b.txt");
    files.write("parts/a.txt", "aa");
    files.write("parts/b.txt", "bbb");
    asset::Assets assets(files.source());
    assets.add_type<int>(
        "level", {".level"}, [&assets](std::string_view text, std::string_view /*path*/) {
            int total = 0;
            for (const std::string_view part : {text.substr(0, 11), text.substr(12)}) {
                auto read = assets.read(part, "part");
                if (!read) {
                    return slash::Result<int>(read.error());
                }
                total += static_cast<int>(read.value().size());
            }
            return slash::Result<int>(total);
        });
    auto level = assets.load<int>("levels/one.level").value();
    CHECK(*level == 5);
    CHECK(assets.poll().empty());

    files.write("parts/b.txt", "bbbbbb");
    const auto changes = assets.poll();
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].path == "levels/one.level");
    CHECK(changes[0].version == 2);
    CHECK(changes[1].path == "parts/b.txt");
    CHECK(*level == 8);
    files.write("parts/a.txt", "a");
    CHECK(assets.poll().size() == 2);
    CHECK(*level == 7);
    REQUIRE(assets.read("parts/c.txt", "part").error().code == slash::ErrorCode::NotFound);
    files.write("notes.txt", "x");
    REQUIRE(assets.read("notes.txt", "note").ok());
    files.write("notes.txt", "xy");
    const auto notes = assets.poll();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].path == "notes.txt");
}

TEST_CASE("a path names a form of its file after \"::\", which reloads with the file") {
    static_assert(asset::file_of("props/crate.model.json::burnt") == "props/crate.model.json");
    static_assert(asset::subresource_of("props/crate.model.json::burnt") == "burnt");
    static_assert(asset::subresource_of("props/crate.model.json").empty());
    MemoryFiles files;
    files.write("levels/one.level", "abc");
    asset::Assets assets(files.source());
    assets.add_type<int>("level", {".level"}, [](std::string_view text, std::string_view path) {
        const int size = static_cast<int>(text.size());
        return slash::Result<int>(asset::subresource_of(path) == "twice" ? size * 2 : size);
    });
    auto plain = assets.load<int>("levels/one.level").value();
    auto twice = assets.load<int>("levels/one.level::twice").value();
    CHECK(*plain == 3);
    CHECK(*twice == 6);
    CHECK(assets.list().size() == 2);

    files.write("levels/one.level", "abcd");
    const auto changes = assets.poll();
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].path == "levels/one.level");
    CHECK(changes[1].path == "levels/one.level::twice");
    CHECK(*plain == 4);
    CHECK(*twice == 8);

    CHECK(assets.load<int>("levels/one.level::").error().message ==
          "\"levels/one.level::\" names nothing after \"::\"");
    CHECK(assets.load<int>("levels/../one.level::twice").error().code ==
          slash::ErrorCode::InvalidArgument);
}

TEST_CASE("code makes assets at made paths") {
    MemoryFiles files;
    asset::Assets assets(files.source());

    CHECK(asset::is_made_path("made:minimap"));
    CHECK(asset::is_made_path("made:levels/2.ground"));
    CHECK_FALSE(asset::is_made_path("made:"));
    CHECK_FALSE(asset::is_made_path("made:a b"));
    CHECK_FALSE(asset::is_made_path("minimap.json"));

    const auto missing = assets.load<std::string>("made:note");
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().code == slash::ErrorCode::NotFound);
    CHECK(missing.error().message.find("gameplay code makes it") != std::string::npos);

    REQUIRE(assets.put<std::string>("made:note", "first", 5).ok());
    auto note = assets.load<std::string>("made:note");
    REQUIRE(note.ok());
    CHECK(*note.value() == "first");
    CHECK(note.value().version() == 1);

    REQUIRE(assets.put<std::string>("made:note", "second", 6).ok());
    CHECK(*note.value() == "second");
    CHECK(note.value().version() == 2);
    CHECK(assets.poll().empty());
    CHECK(*note.value() == "second");

    CHECK_FALSE(assets.load<json::Value>("made:note").ok());
    REQUIRE(assets.put<json::Value>("made:note", json::Value(3)).ok());
    CHECK(*assets.load<json::Value>("made:note").value() == json::Value(3));
    CHECK(*note.value() == "second");

    const auto listed = assets.list();
    REQUIRE(listed.size() == 1);
    CHECK(listed[0].path == "made:note");
    CHECK(listed[0].type == "json");
    CHECK(listed[0].version == 3);

    CHECK_FALSE(assets.put<std::string>("notes/made.txt", "x").ok());
    CHECK(assets.drop("made:note"));
    CHECK_FALSE(assets.drop("made:note"));
    CHECK_FALSE(assets.load<json::Value>("made:note").ok());
}

TEST_CASE("a world keeps the assets its modules load from") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    entt::registry registry;
    CHECK(asset::assets_of(registry) == nullptr);
    asset::attach(registry, assets);
    CHECK(asset::assets_of(registry) == &assets);
}

TEST_CASE("folder_source open validates paths and streams files without escapes") {
    const std::filesystem::path root = std::filesystem::absolute("slash_test_folder_stream");
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories((root / "audio").string()).ok());
    REQUIRE(slash::platform::write_file((root / "audio" / "clip.bin").string(), "abcdef").ok());
    REQUIRE(slash::platform::write_file((root / "secret.bin").string(), "nope").ok());

    auto source = asset::folder_source((root / "audio").string());
    REQUIRE(source.open);

    auto ok = source.open("clip.bin");
    REQUIRE(ok.ok());
    std::array<std::byte, 6> buf{};
    CHECK(ok.value()->read(buf) == 6);
    CHECK(std::string_view(reinterpret_cast<const char*>(buf.data()), 6) == "abcdef");
    ok.value()->close();

    CHECK_FALSE(source.open("../secret.bin").ok());
    CHECK_FALSE(source.open("./clip.bin").ok());
    CHECK_FALSE(source.open("/etc/passwd").ok());
    CHECK_FALSE(source.open("sub\\clip.bin").ok());
    CHECK_FALSE(source.open("CON.txt").ok());

    asset::Assets assets(source);
    CHECK(assets.can_open_stream());
    auto opened = assets.open_stream("clip.bin::stream");
    REQUIRE(opened.ok());
    CHECK(opened.value()->size() == 6);
    opened.value()->close();
    CHECK_FALSE(assets.open_stream("../secret.bin").ok());

    std::filesystem::remove_all(root);
}
