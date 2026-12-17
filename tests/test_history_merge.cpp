#include "slash/core/json.hpp"
#include "slash/history/merge.hpp"
#include "slash/history/text_diff.hpp"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>

namespace json = slash::json;
namespace history = slash::history;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

std::optional<std::string> opt(std::string_view text) {
    return std::string(text);
}

} // namespace

TEST_CASE("test_history_merge merge_files takes the side that changed and keeps equal changes") {
    const history::MergeResult text =
        history::merge_files("a.txt", opt("x\n"), opt("x\n"), opt("y\n"));
    REQUIRE(text.bytes.has_value());
    CHECK(*text.bytes == "y\n");
    CHECK(text.clean());

    const history::MergeResult binary = history::merge_files("a.bin", opt("x"), opt("y"), opt("y"));
    REQUIRE(binary.bytes.has_value());
    CHECK(*binary.bytes == "y");
    CHECK(binary.clean());

    const history::MergeResult removed =
        history::merge_files("a.bin", opt("x"), std::nullopt, opt("x"));
    CHECK_FALSE(removed.bytes.has_value());
    CHECK(removed.clean());
}

TEST_CASE("test_history_merge a JSON file merges key by key and keeps mine's bytes when the result "
          "is mine") {
    const std::string base = R"({"a": 1, "b": 1})";
    const std::string mine = R"({"a": 2, "b": 1})";
    const std::string theirs = R"({"a": 1, "b": 3})";
    const history::MergeResult merged =
        history::merge_files("config.json", opt(base), opt(mine), opt(theirs));
    REQUIRE(merged.bytes.has_value());
    CHECK(merged.clean());
    CHECK(parse(*merged.bytes) == parse(R"({"a": 2, "b": 3})"));
    CHECK(merged.bytes->ends_with("\n"));

    const std::string odd = R"({ "a":2,"b":1 })";
    const history::MergeResult kept =
        history::merge_files("config.json", opt(base), opt(odd), opt(base));
    REQUIRE(kept.bytes.has_value());
    CHECK(kept.clean());
    CHECK(*kept.bytes == odd);
}

TEST_CASE(
    "test_history_merge arrays merge whole and both changing one is a conflict at its pointer") {
    const history::MergeResult result = history::merge_files(
        "data.json", opt(R"({"p": [1, 2]})"), opt(R"({"p": [1, 3]})"), opt(R"({"p": [4, 2]})"));
    REQUIRE(result.bytes.has_value());
    REQUIRE(result.conflicts.size() == 1);
    const history::MergeConflict& conflict = result.conflicts.front();
    CHECK(conflict.at == "/p");
    CHECK(conflict.base == opt("[1,2]"));
    CHECK(conflict.mine == opt("[1,3]"));
    CHECK(conflict.theirs == opt("[4,2]"));
    CHECK(parse(*result.bytes) == parse(R"({"p": [1, 3]})"));
}

TEST_CASE("test_history_merge a scene file merges by entity, component and field") {
    const std::string base = R"({
        "entities": {
            "crate": {
                "components": {
                    "Transform2D": {"position": [64, 180]},
                    "Sprite2D": {"texture": "textures/crate.png"}
                }
            },
            "sign": {"components": {"Transform2D": {"position": [0, 0]}}}
        }
    })";
    const std::string mine = R"({
        "entities": {
            "crate": {
                "components": {
                    "Transform2D": {"position": [64, 180]},
                    "Sprite2D": {"texture": "textures/wood.png"}
                }
            },
            "sign": {"components": {"Transform2D": {"position": [0, 0]}}},
            "gun/barrel": {"components": {"Transform2D": {"position": [10, 20]}}}
        }
    })";
    const std::string theirs = R"({
        "entities": {
            "crate": {
                "components": {
                    "Transform2D": {"position": [96, 180]},
                    "Sprite2D": {"texture": "textures/crate.png"}
                }
            },
            "sign": {"components": {"Transform2D": {"position": [0, 0]}}}
        }
    })";
    const history::MergeResult clean =
        history::merge_files("levels/yard.scene.json", opt(base), opt(mine), opt(theirs));
    REQUIRE(clean.bytes.has_value());
    CHECK(clean.clean());
    const json::Value merged = parse(*clean.bytes);
    CHECK(
        parse(json::write(*merged.find("entities")->find("crate")->find("components"))) ==
        parse(
            R"({"Transform2D": {"position": [96, 180]}, "Sprite2D": {"texture": "textures/wood.png"}})"));
    CHECK(merged.find("entities")->find("gun/barrel") != nullptr);

    const std::string removed = R"({
        "entities": {
            "sign": {"components": {"Transform2D": {"position": [0, 0]}}}
        }
    })";
    const history::MergeResult conflict =
        history::merge_files("levels/yard.scene.json", opt(base), opt(removed), opt(theirs));
    REQUIRE(conflict.conflicts.size() == 1);
    CHECK(conflict.conflicts.front().at == "/entities/crate");
    CHECK(conflict.conflicts.front().mine == std::nullopt);
    REQUIRE(conflict.bytes.has_value());
    CHECK(parse(*conflict.bytes).find("entities")->find("crate") == nullptr);
}

TEST_CASE(
    "test_history_merge text merges by lines and conflicts where both changed the same lines") {
    const history::MergeResult clean = history::merge_files(
        "notes.txt", opt("a\nb\nc\nd\n"), opt("a\nB\nc\nd\n"), opt("a\nb\nc\nD\n"));
    REQUIRE(clean.bytes.has_value());
    CHECK(clean.clean());
    CHECK(*clean.bytes == "a\nB\nc\nD\n");

    const history::MergeResult conflict =
        history::merge_files("notes.txt", opt("a\nb\nc\n"), opt("a\nB\nc\n"), opt("a\nother\nc\n"));
    REQUIRE(conflict.bytes.has_value());
    CHECK(*conflict.bytes == "a\nB\nc\n");
    REQUIRE(conflict.conflicts.size() == 1);
    CHECK(conflict.conflicts.front().at == "lines 2-2");

    const history::MergeResult crlf =
        history::merge_files("win.txt", opt("a\r\nb\r\n"), opt("A\r\nb\r\n"), opt("a\r\nB\r\n"));
    REQUIRE(crlf.bytes.has_value());
    CHECK(crlf.clean());
    CHECK(*crlf.bytes == "A\r\nB\r\n");
}

TEST_CASE("test_history_merge binary and oversized files merge whole") {
    const std::string base("a\0b", 3);
    const std::string mine("a\0c", 3);
    const std::string theirs("a\0d", 3);
    const history::MergeResult binary =
        history::merge_files("blob.bin", opt(base), opt(mine), opt(theirs));
    REQUIRE(binary.bytes.has_value());
    CHECK(*binary.bytes == mine);
    REQUIRE(binary.conflicts.size() == 1);
    CHECK(binary.conflicts.front().at.empty());

    const history::MergeResult added =
        history::merge_files("notes.txt", std::nullopt, opt("one\n"), opt("two\n"));
    REQUIRE(added.bytes.has_value());
    CHECK(*added.bytes == "one\n");
    REQUIRE(added.conflicts.size() == 1);
    CHECK(added.conflicts.front().at.empty());
}

TEST_CASE("test_history_merge line_diff is unchanged by the shared line matching") {
    using history::line_diff;
    CHECK(line_diff("a\n", "a\n").empty());
    CHECK(line_diff("", "a\nb\n") == "--- before\n+++ after\n@@ -0,0 +1,2 @@\n+a\n+b\n");
    const std::string before = "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n";
    const std::string after = "1\n2\n3\n4\n5\nsix\n7\n8\n9\n10\n";
    CHECK(line_diff(before, after) ==
          "--- before\n+++ after\n@@ -3,7 +3,7 @@\n 3\n 4\n 5\n-6\n+six\n 7\n 8\n 9\n");
}

TEST_CASE("test_history_merge a file deleted on one side and edited on the other is a conflict") {
    // Theirs appended a line to a file mine deleted: the file stays deleted, as a conflict.
    const history::MergeResult appended =
        history::merge_files("a.txt", opt("a\nb\nc\n"), std::nullopt, opt("a\nb\nc\nd\n"));
    CHECK_FALSE(appended.bytes.has_value());
    REQUIRE(appended.conflicts.size() == 1);
    CHECK(appended.conflicts[0].at.empty());
    CHECK_FALSE(appended.conflicts[0].mine.has_value());
    CHECK(appended.conflicts[0].theirs == opt("a\nb\nc\nd\n"));

    // Mine edited a file theirs deleted: mine is kept.
    const history::MergeResult edited =
        history::merge_files("a.txt", opt("a\nb\nc\n"), opt("a\nB\nc\n"), std::nullopt);
    CHECK(edited.bytes == opt("a\nB\nc\n"));
    REQUIRE(edited.conflicts.size() == 1);
    CHECK_FALSE(edited.conflicts[0].theirs.has_value());
}

TEST_CASE("test_history_merge changes to different lines merge, however close") {
    // Edits of neighbouring lines.
    const history::MergeResult adjacent =
        history::merge_files("a.txt", opt("a\nb\nc\n"), opt("A\nb\nc\n"), opt("a\nB\nc\n"));
    CHECK(adjacent.bytes == opt("A\nB\nc\n"));
    CHECK(adjacent.clean());

    // An insertion just before a line the other side edited, and just after it, both merge.
    const history::MergeResult before =
        history::merge_files("a.txt", opt("a\nb\nc\n"), opt("a\nX\nb\nc\n"), opt("a\nB\nc\n"));
    CHECK(before.bytes == opt("a\nX\nB\nc\n"));
    CHECK(before.clean());
    const history::MergeResult after =
        history::merge_files("a.txt", opt("a\nb\nc\n"), opt("a\nb\nX\nc\n"), opt("a\nB\nc\n"));
    CHECK(after.bytes == opt("a\nB\nX\nc\n"));
    CHECK(after.clean());

    // A deletion next to an edit.
    const history::MergeResult deleted =
        history::merge_files("a.txt", opt("a\nb\nc\n"), opt("a\nc\n"), opt("a\nb\nC\n"));
    CHECK(deleted.bytes == opt("a\nC\n"));
    CHECK(deleted.clean());
}

TEST_CASE("test_history_merge two insertions at one place are a conflict unless they agree") {
    const history::MergeResult differ =
        history::merge_files("a.txt", opt("a\nb\n"), opt("a\nX\nb\n"), opt("a\nY\nb\n"));
    CHECK(differ.bytes == opt("a\nX\nb\n"));
    REQUIRE(differ.conflicts.size() == 1);
    CHECK(differ.conflicts[0].at == "lines 2-1");
    CHECK(differ.conflicts[0].base == opt(""));
    CHECK(differ.conflicts[0].mine == opt("X\n"));
    CHECK(differ.conflicts[0].theirs == opt("Y\n"));

    // Both inserting the same line merges once, and an insertion inside a range the other
    // side replaced is a conflict.
    const history::MergeResult agree = history::merge_files(
        "a.txt", opt("a\nb\nc\n"), opt("a\nX\nb\nc\nZ\n"), opt("a\nX\nb\nC\n"));
    CHECK(agree.bytes == opt("a\nX\nb\nC\nZ\n"));
    CHECK(agree.clean());
    const history::MergeResult inside = history::merge_files(
        "a.txt", opt("a\nb\nc\nd\n"), opt("a\nb\nX\nc\nd\n"), opt("a\nB\nC\nd\n"));
    CHECK(inside.bytes == opt("a\nb\nX\nc\nd\n"));
    CHECK(inside.conflicts.size() == 1);
}

TEST_CASE("test_history_merge text too large or not UTF-8 merges whole") {
    const std::string big(300 * 1024, 'x');
    const history::MergeResult large =
        history::merge_files("a.txt", opt(big + "\n"), opt(big + "\ny\n"), opt("z\n" + big + "\n"));
    REQUIRE(large.conflicts.size() == 1);
    CHECK(large.conflicts[0].at.empty());
    CHECK(large.bytes == opt(big + "\ny\n"));

    const history::MergeResult latin1 =
        history::merge_files("a.txt", opt("a\n\xE9\n"), opt("A\n\xE9\n"), opt("a\n\xE9\nb\n"));
    REQUIRE(latin1.conflicts.size() == 1);
    CHECK(latin1.conflicts[0].at.empty());
}

TEST_CASE("test_history_merge JSON that doesn't parse merges as text") {
    const history::MergeResult broken =
        history::merge_files("a.json", opt("{\"a\": 1,\n\"b\": 2,\n"),
                             opt("{\"a\": 3,\n\"b\": 2,\n"), opt("{\"a\": 1,\n\"b\": 4,\n"));
    CHECK(broken.bytes == opt("{\"a\": 3,\n\"b\": 4,\n"));
    CHECK(broken.clean());
}

TEST_CASE("test_history_merge JSON keeps theirs' bytes, escapes pointers and conflicts on adds") {
    // Mine changed nothing that survives: the result is theirs, byte for byte.
    const history::MergeResult theirs_kept = history::merge_files(
        "a.json", opt(R"({"a": 1})"), opt(R"({"a": 1 })"), opt(R"({ "a":2 })"));
    CHECK(theirs_kept.bytes == opt(R"({ "a":2 })"));
    CHECK(theirs_kept.clean());

    const history::MergeResult escaped =
        history::merge_files("a.json", opt(R"({"a/b": 1, "c~d": 1})"),
                             opt(R"({"a/b": 2, "c~d": 1})"), opt(R"({"a/b": 3, "c~d": 1})"));
    REQUIRE(escaped.conflicts.size() == 1);
    CHECK(escaped.conflicts[0].at == "/a~1b");

    // Both added the same key with different values.
    const history::MergeResult added = history::merge_files(
        "a.json", opt(R"({"a": 1})"), opt(R"({"a": 1, "k": 2})"), opt(R"({"a": 1, "k": 3})"));
    REQUIRE(added.conflicts.size() == 1);
    CHECK(added.conflicts[0].at == "/k");
    CHECK_FALSE(added.conflicts[0].base.has_value());
    CHECK(parse(*added.bytes) == parse(R"({"a": 1, "k": 2})"));

    // Both made the file with different contents.
    const history::MergeResult made =
        history::merge_files("a.json", std::nullopt, opt(R"({"a": 1})"), opt(R"({"a": 2})"));
    REQUIRE(made.conflicts.size() == 1);
    CHECK(made.conflicts[0].at.empty());
    CHECK(made.bytes == opt(R"({"a": 1})"));
}
