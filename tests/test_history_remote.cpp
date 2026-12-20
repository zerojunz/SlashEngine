#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/history/remote.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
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

history::Store open_store(const std::string& path) {
    auto opened = history::Store::open(path);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

std::unique_ptr<history::Remote> open_folder(const std::string& dir,
                                             const std::string& local_dir = {}) {
    auto opened = history::open_folder_remote(dir, local_dir);
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

json::Value make_entry(std::int64_t n, std::string_view command) {
    return json::Value(json::Object{
        {"id", "id-" + std::to_string(n)},
        {"n", n},
        {"time", "2026-12-21T00:00:00.000Z"},
        {"client", "agent"},
        {"change", n},
        {"command", std::string(command)},
        {"params", json::Object{}},
    });
}

json::Value make_label(std::int64_t change, std::string_view text) {
    return json::Value(json::Object{
        {"label", json::Object{{"change", change}, {"text", std::string(text)}}},
    });
}

json::Value make_dropped(std::string_view object_hash) {
    return json::Value(json::Object{
        {"dropped", json::Object{{"snapshot", std::string(object_hash)}}},
    });
}

}

TEST_CASE("history remote validation helpers enforce writer and hash rules") {
    CHECK(history::is_valid_writer_component("m1"));
    CHECK(history::is_valid_writer_component("20261221-100000_a1.b2-c3"));
    CHECK(history::is_valid_writer_component(std::string(128, 'a')));
    CHECK_FALSE(history::is_valid_writer_component(""));
    CHECK_FALSE(history::is_valid_writer_component("."));
    CHECK_FALSE(history::is_valid_writer_component(".."));
    CHECK_FALSE(history::is_valid_writer_component("a/b"));
    CHECK_FALSE(history::is_valid_writer_component("a\\b"));
    CHECK_FALSE(history::is_valid_writer_component("has space"));
    CHECK_FALSE(history::is_valid_writer_component(std::string(129, 'a')));

    const auto ok_writer = history::parse_writer_key("machine-1/session_2.0");
    REQUIRE(ok_writer.has_value());
    CHECK(ok_writer->machine == "machine-1");
    CHECK(ok_writer->session == "session_2.0");

    CHECK_FALSE(history::parse_writer_key("").has_value());
    CHECK_FALSE(history::parse_writer_key("onlyone").has_value());
    CHECK_FALSE(history::parse_writer_key("../x/s1").has_value());
    CHECK_FALSE(history::parse_writer_key("m1/../s1").has_value());
    CHECK_FALSE(history::parse_writer_key("m1/s1/extra").has_value());
    CHECK_FALSE(history::parse_writer_key("m1/.").has_value());
    CHECK_FALSE(history::parse_writer_key("m1/..").has_value());
    CHECK_FALSE(history::parse_writer_key("m1/s 1").has_value());
    CHECK_FALSE(history::parse_writer_key("m1\\s1").has_value());

    const std::string good_hash = slash::sha256_hex("payload");
    CHECK(history::is_valid_object_hash(good_hash));
    std::string upper_hash = good_hash;
    upper_hash[0] = 'A';
    CHECK_FALSE(history::is_valid_object_hash(upper_hash));
    CHECK_FALSE(history::is_valid_object_hash(good_hash.substr(0, 63)));
    CHECK_FALSE(history::is_valid_object_hash(good_hash + "0"));
    std::string bad_char = good_hash;
    bad_char[5] = 'g';
    CHECK_FALSE(history::is_valid_object_hash(bad_char));
}

TEST_CASE(
    "FolderRemote handles all five operations and counts raw lines including labels and dropped") {
    const TempDir root("history_remote_folder_ops");
    const std::string store_dir = root.path + "/remote";
    auto remote = open_folder(store_dir);

    auto empty_heads = remote->heads();
    REQUIRE(empty_heads.ok());
    CHECK(empty_heads.value().empty());

    const std::string obj_a = "alpha bytes";
    const std::string hash_a = slash::sha256_hex(obj_a);
    const std::string obj_b = "beta bytes";
    const std::string hash_b = slash::sha256_hex(obj_b);

    auto missing_before = remote->missing(std::vector<std::string>{hash_a, hash_b, hash_a});
    REQUIRE(missing_before.ok());
    REQUIRE(missing_before.value().size() == 2);
    CHECK(missing_before.value()[0] == hash_a);
    CHECK(missing_before.value()[1] == hash_b);

    const std::vector<json::Value> batch1 = {
        make_entry(1, "entity.create"),
        make_label(1, "add crate"),
        make_dropped(hash_b),
    };
    const std::map<std::string, std::string> objects1 = {{hash_a, obj_a}, {hash_b, obj_b}};

    auto put1 = remote->put("m1/s1", batch1, objects1);
    REQUIRE_MESSAGE(put1.ok(), (put1.ok() ? std::string() : put1.error().message));
    CHECK(put1.value().stored == 2);
    CHECK(put1.value().appended == 3);
    CHECK(put1.value().total == 3);

    auto put_dup = remote->put("m1/s1", {make_entry(2, "component.set")}, objects1);
    REQUIRE(put_dup.ok());
    CHECK(put_dup.value().stored == 0);
    CHECK(put_dup.value().appended == 1);
    CHECK(put_dup.value().total == 4);

    auto missing_after = remote->missing(std::vector<std::string>{hash_a, hash_b});
    REQUIRE(missing_after.ok());
    CHECK(missing_after.value().empty());

    auto heads = remote->heads();
    REQUIRE(heads.ok());
    REQUIRE(heads.value().size() == 1);
    CHECK(heads.value().at("m1/s1") == 4);

    auto page1 = remote->lines("m1/s1", 0, 2);
    REQUIRE(page1.ok());
    CHECK(page1.value().writer == "m1/s1");
    CHECK(page1.value().after == 0);
    CHECK(page1.value().total == 4);
    CHECK(page1.value().more);
    REQUIRE(page1.value().lines.size() == 2);
    CHECK(json::string_at(page1.value().lines[0], "command") == "entity.create");
    CHECK(page1.value().lines[1].find("label") != nullptr);

    auto page2 = remote->lines("m1/s1", 2, 10);
    REQUIRE(page2.ok());
    CHECK(page2.value().after == 2);
    CHECK(page2.value().total == 4);
    CHECK_FALSE(page2.value().more);
    REQUIRE(page2.value().lines.size() == 2);
    CHECK(page2.value().lines[0].find("dropped") != nullptr);
    CHECK(json::string_at(page2.value().lines[1], "command") == "component.set");

    auto page_past = remote->lines("m1/s1", 10, 5);
    REQUIRE(page_past.ok());
    CHECK(page_past.value().lines.empty());
    CHECK(page_past.value().total == 4);
    CHECK_FALSE(page_past.value().more);

    auto page_default_limit = remote->lines("m1/s1", 0, 0);
    REQUIRE(page_default_limit.ok());
    CHECK(page_default_limit.value().lines.size() == 4);

    auto found_obj = remote->object(hash_a);
    REQUIRE(found_obj.ok());
    CHECK(found_obj.value() == obj_a);

    const std::string absent_hash = slash::sha256_hex("not stored");
    auto missing_obj = remote->object(absent_hash);
    REQUIRE_FALSE(missing_obj.ok());
    CHECK(missing_obj.error().code == slash::ErrorCode::NotFound);
}

TEST_CASE("FolderRemote rejects invalid writers, hashes, lines, and self-pointing stores") {
    const TempDir root("history_remote_security");
    const std::string remote_dir = root.path + "/remote";
    const std::string local_dir = root.path + "/local";
    REQUIRE(platform::create_directories(local_dir).ok());

    auto self_same = history::open_folder_remote(local_dir, local_dir);
    CHECK_FALSE(self_same.ok());
    CHECK(self_same.error().code == slash::ErrorCode::InvalidArgument);

    auto self_dotdot = history::open_folder_remote(local_dir + "/../local", local_dir);
    CHECK_FALSE(self_dotdot.ok());
    CHECK(self_dotdot.error().code == slash::ErrorCode::InvalidArgument);

    auto remote = open_folder(remote_dir, local_dir);

    for (const std::string_view bad_writer :
         {"../x/s1", "m1/../s1", "m1/s1/extra", "m1/.", "m1/s 1", "bad"}) {
        CHECK_FALSE(remote->lines(bad_writer, 0, 10).ok());
        CHECK_FALSE(remote->put(bad_writer, {make_entry(1, "cmd")}, {}).ok());
    }

    CHECK_FALSE(remote->lines("m1/s1", -1, 10).ok());
    CHECK_FALSE(remote->missing(std::vector<std::string>{"NOTHEX"}).ok());
    CHECK_FALSE(remote->object("short").ok());

    const std::string bad_bytes = "tampered";
    const std::string wrong_hash = slash::sha256_hex("expected");
    auto mismatch = remote->put("m1/s1", {make_entry(1, "cmd")}, {{wrong_hash, bad_bytes}});
    REQUIRE_FALSE(mismatch.ok());
    CHECK(mismatch.error().code == slash::ErrorCode::InvalidArgument);

    auto heads_after = remote->heads();
    REQUIRE(heads_after.ok());
    CHECK(heads_after.value().empty());
    CHECK_FALSE(remote->object(wrong_hash).ok());

    auto non_object_line = remote->put("m1/s1", {json::Value("not an object")}, {});
    REQUIRE_FALSE(non_object_line.ok());
    CHECK(non_object_line.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(remote->heads().value().empty());

    std::vector<std::string> too_many_hashes(history::kMaxObjectsPerRequest + 1,
                                             slash::sha256_hex("x"));
    CHECK_FALSE(remote->missing(too_many_hashes).ok());

    std::vector<json::Value> too_many_lines(history::kMaxLinesPerRequest + 1, make_entry(1, "a"));
    CHECK_FALSE(remote->put("m1/s1", too_many_lines, {}).ok());
}

TEST_CASE("FolderRemote ignores invalid writer directories in heads") {
    const TempDir root("history_remote_bad_writer_dir");
    const std::string store_dir = root.path + "/remote";
    auto store = open_store(store_dir);
    REQUIRE(store.append({"good-m", "good-s"}, make_entry(1, "a")).ok());
    REQUIRE(store.append({"bad m", "s1"}, make_entry(1, "b")).ok());

    auto remote = open_folder(store_dir);
    auto heads = remote->heads();
    REQUIRE(heads.ok());
    REQUIRE(heads.value().size() == 1);
    CHECK(heads.value().contains("good-m/good-s"));
}

TEST_CASE("answer_history_request round-trips all five ops and rejects bad requests") {
    const TempDir root("history_remote_wire");
    auto store = open_store(root.path + "/store");

    const std::string data_bytes("binary\0payload", 14);
    const std::string hash = slash::sha256_hex(data_bytes);

    auto unknown = history::answer_history_request(store, "nope", json::Value(json::Object{}));
    REQUIRE_FALSE(unknown.ok());
    CHECK(unknown.error().code == slash::ErrorCode::NotFound);

    auto not_obj = history::answer_history_request(store, "heads", json::Value(json::Array{}));
    REQUIRE_FALSE(not_obj.ok());
    CHECK(not_obj.error().code == slash::ErrorCode::InvalidArgument);

    auto missing_req = history::answer_history_request(
        store, "missing", json::Value(json::Object{{"objects", json::Array{hash}}}));
    REQUIRE(missing_req.ok());
    const json::Value* missing_list = missing_req.value().find("missing");
    REQUIRE(missing_list != nullptr);
    REQUIRE(missing_list->is_array());
    REQUIRE(missing_list->as_array().size() == 1);
    CHECK(missing_list->as_array()[0].as_string() == hash);

    auto bad_b64 =
        history::answer_history_request(store, "put",
                                        json::Value(json::Object{
                                            {"writer", "m1/s1"},
                                            {"lines", json::Array{make_entry(1, "a")}},
                                            {"objects", json::Object{{hash, "!!!not-base64!!!"}}},
                                        }));
    REQUIRE_FALSE(bad_b64.ok());
    CHECK(bad_b64.error().code == slash::ErrorCode::InvalidArgument);
    CHECK_FALSE(store.has(hash));

    auto bad_obj_type = history::answer_history_request(store, "put",
                                                        json::Value(json::Object{
                                                            {"writer", "m1/s1"},
                                                            {"lines", json::Array{}},
                                                            {"objects", json::Object{{hash, 123}}},
                                                        }));
    REQUIRE_FALSE(bad_obj_type.ok());
    CHECK(bad_obj_type.error().code == slash::ErrorCode::InvalidArgument);

    auto put_req = history::answer_history_request(
        store, "put",
        json::Value(json::Object{
            {"writer", "m1/s1"},
            {"lines", json::Array{make_entry(1, "entity.create"), make_label(1, "spawn")}},
            {"objects", json::Object{{hash, slash::base64_encode(data_bytes)}}},
        }));
    REQUIRE_MESSAGE(put_req.ok(), (put_req.ok() ? std::string() : put_req.error().message));
    CHECK(put_req.value().find("stored")->as_int() == 1);
    CHECK(put_req.value().find("appended")->as_int() == 2);
    CHECK(put_req.value().find("total")->as_int() == 2);

    auto heads_req = history::answer_history_request(store, "heads", json::Value(json::Object{}));
    REQUIRE(heads_req.ok());
    const json::Value* heads_map = heads_req.value().find("heads");
    REQUIRE(heads_map != nullptr);
    REQUIRE(heads_map->is_object());
    CHECK(heads_map->find("m1/s1")->as_int() == 2);

    auto lines_req = history::answer_history_request(
        store, "lines", json::Value(json::Object{{"writer", "m1/s1"}, {"after", 0}, {"limit", 1}}));
    REQUIRE(lines_req.ok());
    CHECK(lines_req.value().find("writer")->as_string() == "m1/s1");
    CHECK(lines_req.value().find("after")->as_int() == 0);
    CHECK(lines_req.value().find("total")->as_int() == 2);
    CHECK(lines_req.value().find("more")->as_bool());
    CHECK(lines_req.value().find("lines")->as_array().size() == 1);

    auto bad_lines_type = history::answer_history_request(
        store, "lines", json::Value(json::Object{{"writer", "m1/s1"}, {"after", "zero"}}));
    REQUIRE_FALSE(bad_lines_type.ok());
    CHECK(bad_lines_type.error().code == slash::ErrorCode::InvalidArgument);

    auto bad_limit_neg = history::answer_history_request(
        store, "lines", json::Value(json::Object{{"writer", "m1/s1"}, {"limit", -5}}));
    REQUIRE_FALSE(bad_limit_neg.ok());
    CHECK(bad_limit_neg.error().code == slash::ErrorCode::InvalidArgument);

    auto obj_req =
        history::answer_history_request(store, "object", json::Value(json::Object{{"hash", hash}}));
    REQUIRE(obj_req.ok());
    CHECK(obj_req.value().find("hash")->as_string() == hash);
    const auto decoded = slash::base64_decode(obj_req.value().find("data")->as_string());
    REQUIRE(decoded.has_value());
    CHECK(*decoded == data_bytes);
}

TEST_CASE("open_remote dispatches empty, relative folder, self-pointing, and network rules") {
    const TempDir root("history_remote_open");
    const std::string project_root = root.path + "/project";
    const std::string local_store = project_root + "/history";
    REQUIRE(platform::create_directories(local_store).ok());

    history::Settings empty_settings;
    auto none = history::open_remote(empty_settings);
    REQUIRE(none.ok());
    CHECK(none.value() == nullptr);

    history::Settings rel_settings;
    rel_settings.server = "../shared-store";
    history::RemoteOptions rel_opts;
    rel_opts.project_root = project_root;
    rel_opts.local_store_dir = local_store;
    auto folder = history::open_remote(rel_settings, rel_opts);
    REQUIRE_MESSAGE(folder.ok(), (folder.ok() ? std::string() : folder.error().message));
    REQUIRE(folder.value() != nullptr);
    CHECK(std::filesystem::weakly_canonical(folder.value()->where()) ==
          std::filesystem::weakly_canonical(root.path + "/shared-store"));

    history::Settings self_settings;
    self_settings.server = "history";
    auto self_err = history::open_remote(self_settings, rel_opts);
    REQUIRE_FALSE(self_err.ok());
    CHECK(self_err.error().code == slash::ErrorCode::InvalidArgument);

    history::Settings http_settings;
    http_settings.server = "http://127.0.0.1:9999";
    history::RemoteOptions no_net;
    no_net.allow_network = false;
    auto denied = history::open_remote(http_settings, no_net);
    REQUIRE_FALSE(denied.ok());
    CHECK(denied.error().code == slash::ErrorCode::PermissionDenied);

    history::RemoteOptions with_net;
    with_net.allow_network = true;
    auto http_stub = history::open_remote(http_settings, with_net);
    REQUIRE_FALSE(http_stub.ok());
    CHECK(http_stub.error().code == slash::ErrorCode::PlatformFailure);
}
