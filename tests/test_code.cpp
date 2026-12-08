#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace command = slash::command;
namespace json = slash::json;
namespace platform = slash::platform;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

constexpr std::string_view kGame = "#include \"slash/world/game_module.hpp\"\n"
                                   "\n"
                                   "int score() { return 1; }\n";

} // namespace

TEST_CASE("code.* read and change the game's C++ as undoable steps") {
    const std::string root = "code_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root + "/src").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"name": "Code", "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(platform::write_file(root + "/src/game.cpp", std::string(kGame)).ok());
    REQUIRE(platform::write_file(root + "/notes.txt", std::string("not code")).ok());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands,
                             command::SessionOptions{.project_root = root, .capture_logs = false});
    const auto ok = [&](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    };
    const auto file = [&](const std::string& path) {
        return platform::read_file(root + "/" + path).value();
    };

    CHECK(ok("code.list", "{}") ==
          parse(R"({"files": [{"lines": 3, "path": "src/game.cpp"}], "sources": ["src"]})"));
    CHECK(ok("code.read", R"({"path": "src/game.cpp"})")["text"] == json::Value(kGame));
    CHECK(ok("code.read", R"({"path": "src/game.cpp", "from": 3, "count": 1})")["text"] ==
          json::Value("int score() { return 1; }\n"));

    // An edit replaces text found once; undo puts it back.
    ok("code.edit",
       R"({"path": "src/game.cpp", "edits": [{"find": "return 1", "replace": "return 2"}]})");
    CHECK(file("src/game.cpp").find("return 2;") != std::string::npos);
    ok("undo", "{}");
    CHECK(file("src/game.cpp") == kGame);
    ok("redo", "{}");
    CHECK(file("src/game.cpp").find("return 2;") != std::string::npos);

    // A find that is missing or found twice changes nothing.
    command::Reply twice = session.call(
        "code.edit",
        parse(R"({"path": "src/game.cpp", "edits": [{"find": "e", "replace": "E"}]})"));
    CHECK_FALSE(twice.ok);
    CHECK(twice.data["path"] == json::Value("/edits/0/find"));
    CHECK(file("src/game.cpp").find("return 2;") != std::string::npos);

    // code.write makes new files in the sources only, and only C++.
    json::Value made = ok("code.write", R"({"path": "src/enemy.hpp", "text": "#pragma once\n"})");
    CHECK(made["created"].as_bool());
    CHECK(file("src/enemy.hpp") == "#pragma once\n");
    CHECK(ok("code.write", R"({"path": "src/enemy.hpp", "text": "#pragma once\n"})")["unchanged"]
              .as_bool());
    const command::Reply outside =
        session.call("code.write", parse(R"({"path": "tools/x.cpp", "text": ""})"));
    CHECK_FALSE(outside.ok);
    CHECK(outside.message.find("gameplay.sources") != std::string::npos);
    command::Reply text = session.call("code.read", parse(R"({"path": "notes.txt"})"));
    CHECK_FALSE(text.ok);
    CHECK(text.data["path"] == json::Value("/path"));
    ok("undo", "{}");
    CHECK_FALSE(std::filesystem::exists(root + "/src/enemy.hpp"));
    std::filesystem::remove_all(root);
}

TEST_CASE("code.* keep to the project: one spelling of a path, no links out, no escapes") {
    const std::string root = "code_project_edges";
    std::filesystem::remove_all(root);
    std::filesystem::remove_all("code_project_outside");
    REQUIRE(platform::create_directories(root + "/src").ok());
    REQUIRE(platform::create_directories("code_project_outside").ok());
    REQUIRE(platform::write_file(root + "/project.json",
                                 R"({"name": "Code", "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(platform::write_file(root + "/src/game.cpp", std::string("int a;\r\nint b;\r\n")).ok());
    REQUIRE(platform::write_file("code_project_outside/secret.h", std::string("// secret\n")).ok());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands,
                             command::SessionOptions{.project_root = root, .capture_logs = false});
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };

    // src/./game.cpp and src//game.cpp are src/game.cpp.
    command::Reply read = call("code.read", R"({"path": "src/./game.cpp"})");
    REQUIRE_MESSAGE(read.ok, read.message);
    CHECK(read.value["path"] == json::Value("src/game.cpp"));
    CHECK(call("code.read", R"({"path": "src//game.cpp"})").ok);

    // Out of the project, by .., an absolute path or a link, fails.
    CHECK_FALSE(call("code.read", R"({"path": "../code_project_outside/secret.h"})").ok);
    const std::string absolute =
        std::filesystem::absolute("code_project_outside/secret.h").generic_string();
    CHECK_FALSE(call("code.read", R"({"path": ")" + absolute + R"("})").ok);
#ifndef _WIN32
    std::filesystem::create_directory_symlink(std::filesystem::absolute("code_project_outside"),
                                              root + "/src/vendor");
    const command::Reply linked = call("code.read", R"({"path": "src/vendor/secret.h"})");
    CHECK_FALSE(linked.ok);
    CHECK(linked.message.find("through a link") != std::string::npos);
    CHECK_FALSE(call("code.write", R"({"path": "src/vendor/new.cpp", "text": "int c;"})").ok);
    CHECK_FALSE(std::filesystem::exists("code_project_outside/new.cpp"));
#endif

    // A find with \n in a file whose lines end in \r\n says so.
    const command::Reply missed = call(
        "code.edit",
        R"({"path": "src/game.cpp", "edits": [{"find": "int a;\nint b;", "replace": "int c;"}]})");
    CHECK_FALSE(missed.ok);
    CHECK(missed.message.find("\\r\\n") != std::string::npos);

    // A whole file over 1 MB is read in parts.
    REQUIRE(platform::write_file(root + "/src/big.cpp", std::string((1U << 20U) + 10U, ' ')).ok());
    CHECK_FALSE(call("code.read", R"({"path": "src/big.cpp"})").ok);
    CHECK(call("code.read", R"({"path": "src/big.cpp", "from": 1, "count": 1})").ok);
    std::filesystem::remove_all(root);
    std::filesystem::remove_all("code_project_outside");
}
