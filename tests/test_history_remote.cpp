#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/remote.hpp"
#include "slash/history/server.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/shared.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <httplib.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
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
    auto missing_token = history::open_remote(http_settings, with_net);
    REQUIRE_FALSE(missing_token.ok());
    CHECK(missing_token.error().code == slash::ErrorCode::InvalidArgument);
    CHECK(missing_token.error().message.find("SLASH_HISTORY_TOKEN") != std::string::npos);

    history::RemoteOptions with_token;
    with_token.allow_network = true;
    with_token.token_override = "secret-token";
    with_token.transport = [](const history::HttpCall&) {
        return slash::Result<history::HttpReply>(history::HttpReply{200, R"({"heads":{}})"});
    };
    auto http_ok = history::open_remote(http_settings, with_token);
    REQUIRE_MESSAGE(http_ok.ok(), (http_ok.ok() ? std::string() : http_ok.error().message));
    REQUIRE(http_ok.value() != nullptr);
    CHECK(http_ok.value()->where() == "http://127.0.0.1:9999");

    history::Settings bad_url_settings;
    bad_url_settings.server = "http://";
    CHECK_FALSE(history::open_remote(bad_url_settings, with_token).ok());

    history::Settings bad_port_settings;
    bad_port_settings.server = "http://127.0.0.1:70000";
    CHECK_FALSE(history::open_remote(bad_port_settings, with_token).ok());
}

TEST_CASE("FolderRemote and answer_history_request enforce expected_after precondition") {
    const TempDir root("history_remote_expected_after");
    auto store = open_store(root.path + "/store");
    auto remote = open_folder(root.path + "/store");

    const std::string bytes = "precondition object";
    const std::string hash = slash::sha256_hex(bytes);

    auto neg = remote->put("m1/s1", {make_entry(1, "a")}, {}, -1);
    REQUIRE_FALSE(neg.ok());
    CHECK(neg.error().code == slash::ErrorCode::InvalidArgument);

    auto wrong_initial = remote->put("m1/s1", {make_entry(1, "a")}, {{hash, bytes}}, 1);
    REQUIRE_FALSE(wrong_initial.ok());
    CHECK(wrong_initial.error().code == slash::ErrorCode::Conflict);
    CHECK(remote->heads().value().empty());
    CHECK_FALSE(store.has(hash));

    auto ok0 = remote->put("m1/s1", {make_entry(1, "a")}, {{hash, bytes}}, 0);
    REQUIRE_MESSAGE(ok0.ok(), (ok0.ok() ? std::string() : ok0.error().message));
    CHECK(ok0.value().total == 1);

    auto stale = remote->put("m1/s1", {make_entry(2, "b")}, {}, 0);
    REQUIRE_FALSE(stale.ok());
    CHECK(stale.error().code == slash::ErrorCode::Conflict);
    CHECK(remote->heads().value().at("m1/s1") == 1);

    auto wire_bad_type =
        history::answer_history_request(store, "put",
                                        json::Value(json::Object{
                                            {"writer", "m1/s1"},
                                            {"lines", json::Array{make_entry(2, "b")}},
                                            {"after", "one"},
                                        }));
    REQUIRE_FALSE(wire_bad_type.ok());
    CHECK(wire_bad_type.error().code == slash::ErrorCode::InvalidArgument);

    auto wire_conflict =
        history::answer_history_request(store, "put",
                                        json::Value(json::Object{
                                            {"writer", "m1/s1"},
                                            {"lines", json::Array{make_entry(2, "b")}},
                                            {"after", 0},
                                        }));
    REQUIRE_FALSE(wire_conflict.ok());
    CHECK(wire_conflict.error().code == slash::ErrorCode::Conflict);

    auto wire_ok = history::answer_history_request(store, "put",
                                                   json::Value(json::Object{
                                                       {"writer", "m1/s1"},
                                                       {"lines", json::Array{make_entry(2, "b")}},
                                                       {"after", 1},
                                                   }));
    REQUIRE_MESSAGE(wire_ok.ok(), (wire_ok.ok() ? std::string() : wire_ok.error().message));
    CHECK(wire_ok.value().find("total")->as_int() == 2);
}

TEST_CASE("HistoryServer auto-generates 32-hex token and serves HttpRemote round-trip") {
    const TempDir root("history_server_roundtrip");
    history::HistoryServerOptions server_opts;
    server_opts.dir = root.path + "/server";
    server_opts.host = "localhost";
    server_opts.port = 0;

    auto server_result = history::HistoryServer::start(server_opts);
    REQUIRE_MESSAGE(server_result.ok(),
                    (server_result.ok() ? std::string() : server_result.error().message));
    auto server = std::move(server_result).value();
    CHECK(server->port() > 0);
    CHECK(server->url() == "http://127.0.0.1:" + std::to_string(server->port()));
    CHECK(server->token().size() == 32);
    CHECK(std::ranges::all_of(
        server->token(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }));

    history::Settings settings;
    settings.server = server->url() + "/";
    history::RemoteOptions remote_opts;
    remote_opts.token_override = server->token();
    auto remote_result = history::open_remote(settings, remote_opts);
    REQUIRE_MESSAGE(remote_result.ok(),
                    (remote_result.ok() ? std::string() : remote_result.error().message));
    auto remote = std::move(remote_result).value();

    auto empty_heads = remote->heads();
    REQUIRE_MESSAGE(empty_heads.ok(),
                    (empty_heads.ok() ? std::string() : empty_heads.error().message));
    CHECK(empty_heads.value().empty());

    const std::string obj_a("first\0binary", 12);
    const std::string hash_a = slash::sha256_hex(obj_a);
    const std::string obj_b = "second object";
    const std::string hash_b = slash::sha256_hex(obj_b);

    auto missing = remote->missing(std::vector<std::string>{hash_a, hash_b});
    REQUIRE(missing.ok());
    REQUIRE(missing.value().size() == 2);

    const std::vector<json::Value> batch = {
        make_entry(1, "entity.create"),
        make_label(1, "hero"),
        make_dropped(hash_b),
    };
    auto put1 = remote->put("m1/s1", batch, {{hash_a, obj_a}, {hash_b, obj_b}}, 0);
    REQUIRE_MESSAGE(put1.ok(), (put1.ok() ? std::string() : put1.error().message));
    CHECK(put1.value().stored == 2);
    CHECK(put1.value().appended == 3);
    CHECK(put1.value().total == 3);

    auto conflict = remote->put("m1/s1", {make_entry(2, "dup")}, {}, 0);
    REQUIRE_FALSE(conflict.ok());
    CHECK(conflict.error().code == slash::ErrorCode::Conflict);

    auto put2 = remote->put("m1/s1", {make_entry(2, "component.set")}, {}, 3);
    REQUIRE(put2.ok());
    CHECK(put2.value().total == 4);

    auto heads = remote->heads();
    REQUIRE(heads.ok());
    REQUIRE(heads.value().size() == 1);
    CHECK(heads.value().at("m1/s1") == 4);

    auto page1 = remote->lines("m1/s1", 0, 2);
    REQUIRE(page1.ok());
    CHECK(page1.value().total == 4);
    CHECK(page1.value().more);
    REQUIRE(page1.value().lines.size() == 2);
    CHECK(page1.value().lines[1].find("label") != nullptr);

    auto page2 = remote->lines("m1/s1", 2, 10);
    REQUIRE(page2.ok());
    CHECK_FALSE(page2.value().more);
    REQUIRE(page2.value().lines.size() == 2);
    CHECK(page2.value().lines[0].find("dropped") != nullptr);

    auto got = remote->object(hash_a);
    REQUIRE(got.ok());
    CHECK(got.value() == obj_a);

    auto missing_after = remote->missing(std::vector<std::string>{hash_a, hash_b});
    REQUIRE(missing_after.ok());
    CHECK(missing_after.value().empty());

    auto not_found = remote->object(slash::sha256_hex("missing"));
    REQUIRE_FALSE(not_found.ok());
    CHECK(not_found.error().code == slash::ErrorCode::NotFound);

    server->stop();
}

TEST_CASE("HistoryServer enforces auth, Origin rejection, and input security over HTTP") {
    const TempDir root("history_server_security");
    history::HistoryServerOptions server_opts;
    server_opts.dir = root.path + "/server";
    server_opts.token = "top-secret-token";
    auto server_result = history::HistoryServer::start(server_opts);
    REQUIRE(server_result.ok());
    auto server = std::move(server_result).value();

    httplib::Client client("127.0.0.1", server->port());
    const httplib::Headers good_auth{{"Authorization", "Bearer top-secret-token"}};
    const httplib::Headers bad_auth{{"Authorization", "Bearer wrong-token"}};

    auto no_auth_res = client.Post("/v1/history/heads", "{}", "application/json");
    REQUIRE(no_auth_res);
    CHECK(no_auth_res->status == 401);
    CHECK(no_auth_res->get_header_value("WWW-Authenticate") == "Bearer");

    auto bad_auth_res = client.Post("/v1/history/heads", bad_auth, "{}", "application/json");
    REQUIRE(bad_auth_res);
    CHECK(bad_auth_res->status == 401);
    CHECK(bad_auth_res->get_header_value("WWW-Authenticate") == "Bearer");

    httplib::Headers origin_headers = good_auth;
    origin_headers.emplace("Origin", "https://evil.example");
    auto origin_res = client.Post("/v1/history/heads", origin_headers, "{}", "application/json");
    REQUIRE(origin_res);
    CHECK(origin_res->status == 403);

    auto empty_body_heads = client.Post("/v1/history/heads", good_auth, "", "application/json");
    REQUIRE(empty_body_heads);
    CHECK(empty_body_heads->status == 200);

    auto bad_json = client.Post("/v1/history/heads", good_auth, "{nope", "application/json");
    REQUIRE(bad_json);
    CHECK(bad_json->status == 400);

    auto unknown_op = client.Post("/v1/history/unknown", good_auth, "{}", "application/json");
    REQUIRE(unknown_op);
    CHECK(unknown_op->status == 404);

    auto traversal =
        client.Post("/v1/history/lines", good_auth,
                    R"({"writer":"../escape/s1","after":0,"limit":10})", "application/json");
    REQUIRE(traversal);
    CHECK(traversal->status == 400);

    const std::string expected_hash = slash::sha256_hex("expected");
    const std::string bad_put = json::write(
        json::Value(json::Object{
            {"writer", "m1/s1"},
            {"lines", json::Array{make_entry(1, "a")}},
            {"objects", json::Object{{expected_hash, slash::base64_encode("tampered")}}},
        }),
        json::Style::Compact);
    auto mismatch = client.Post("/v1/history/put", good_auth, bad_put, "application/json");
    REQUIRE(mismatch);
    CHECK(mismatch->status == 400);

    const std::string bad_b64_put =
        json::write(json::Value(json::Object{
                        {"writer", "m1/s1"},
                        {"lines", json::Array{make_entry(1, "a")}},
                        {"objects", json::Object{{expected_hash, "!!!bad!!!"}}},
                    }),
                    json::Style::Compact);
    auto bad_b64 = client.Post("/v1/history/put", good_auth, bad_b64_put, "application/json");
    REQUIRE(bad_b64);
    CHECK(bad_b64->status == 400);

    auto heads_after = client.Post("/v1/history/heads", good_auth, "{}", "application/json");
    REQUIRE(heads_after);
    CHECK(heads_after->status == 200);
    auto parsed_heads = json::parse(heads_after->body);
    REQUIRE(parsed_heads.ok());
    CHECK(parsed_heads.value().find("heads")->as_object().empty());

    server->stop();
}

TEST_CASE("HistoryServer serializes concurrent puts without losing lines") {
    const TempDir root("history_server_concurrent");
    history::HistoryServerOptions server_opts;
    server_opts.dir = root.path + "/server";
    server_opts.token = "concurrent-token";
    auto server_result = history::HistoryServer::start(server_opts);
    REQUIRE(server_result.ok());
    auto server = std::move(server_result).value();

    constexpr int kThreads = 4;
    constexpr int kPerThread = 10;
    std::atomic<int> failures{0};
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t] {
            history::Settings settings;
            settings.server = server->url();
            history::RemoteOptions opts;
            opts.token_override = server->token();
            auto remote = history::open_remote(settings, opts);
            if (!remote.ok()) {
                failures.fetch_add(1);
                return;
            }
            for (int i = 0; i < kPerThread; ++i) {
                const std::string writer = "m1/s1";
                const std::int64_t n = static_cast<std::int64_t>(t) * 100 + i;
                auto res = remote.value()->put(writer, {make_entry(n, "op")}, {});
                if (!res.ok()) {
                    failures.fetch_add(1);
                }
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    CHECK(failures.load() == 0);

    history::Settings settings;
    settings.server = server->url();
    history::RemoteOptions opts;
    opts.token_override = server->token();
    auto remote = history::open_remote(settings, opts);
    REQUIRE(remote.ok());
    auto heads = remote.value()->heads();
    REQUIRE(heads.ok());
    CHECK(heads.value().at("m1/s1") == kThreads * kPerThread);

    server->stop();
}

TEST_CASE("HttpRemote retries idempotent reads on 503 but never retries put") {
    int heads_calls = 0;
    {
        history::Settings settings;
        settings.server = "http://fake.local";
        history::RemoteOptions opts;
        opts.token_override = "tok";
        opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
            CHECK(call.url == "http://fake.local/v1/history/heads");
            CHECK(call.bearer_token == "tok");
            ++heads_calls;
            if (heads_calls < 3) {
                return history::HttpReply{503, R"({"error":{"message":"busy"}})"};
            }
            return history::HttpReply{200, R"({"heads":{"m1/s1":7}})"};
        };
        auto remote = history::open_remote(settings, opts);
        REQUIRE(remote.ok());
        auto heads = remote.value()->heads();
        REQUIRE_MESSAGE(heads.ok(), (heads.ok() ? std::string() : heads.error().message));
        CHECK(heads_calls == 3);
        CHECK(heads.value().at("m1/s1") == 7);
    }

    const std::string obj_bytes = "retry object";
    const std::string obj_hash = slash::sha256_hex(obj_bytes);
    int object_calls = 0;
    {
        history::Settings settings;
        settings.server = "http://fake.local";
        history::RemoteOptions opts;
        opts.token_override = "tok";
        opts.transport = [&](const history::HttpCall&) -> slash::Result<history::HttpReply> {
            ++object_calls;
            if (object_calls == 1) {
                return slash::make_error(slash::ErrorCode::PlatformFailure, "reset");
            }
            return history::HttpReply{
                200,
                json::write(json::Value(json::Object{{"hash", obj_hash},
                                                     {"data", slash::base64_encode(obj_bytes)}}),
                            json::Style::Compact)};
        };
        auto remote = history::open_remote(settings, opts);
        REQUIRE(remote.ok());
        auto got = remote.value()->object(obj_hash);
        REQUIRE(got.ok());
        CHECK(object_calls == 2);
        CHECK(got.value() == obj_bytes);
    }

    int put_calls = 0;
    {
        history::Settings settings;
        settings.server = "http://fake.local";
        history::RemoteOptions opts;
        opts.token_override = "tok";
        opts.transport = [&](const history::HttpCall&) -> slash::Result<history::HttpReply> {
            ++put_calls;
            return history::HttpReply{503, R"({"error":{"message":"unavailable"}})"};
        };
        auto remote = history::open_remote(settings, opts);
        REQUIRE(remote.ok());
        auto res = remote.value()->put("m1/s1", {make_entry(1, "cmd")}, {}, 0);
        REQUIRE_FALSE(res.ok());
        CHECK(put_calls == 1);
    }

    {
        history::Settings settings;
        settings.server = "http://fake.local";
        history::RemoteOptions opts;
        opts.token_override = "tok";
        opts.transport = [&](const history::HttpCall&) -> slash::Result<history::HttpReply> {
            return history::HttpReply{
                200, json::write(json::Value(json::Object{
                                     {"hash", obj_hash},
                                     {"data", slash::base64_encode("corrupted bytes")},
                                 }),
                                 json::Style::Compact)};
        };
        auto remote = history::open_remote(settings, opts);
        REQUIRE(remote.ok());
        auto bad_obj = remote.value()->object(obj_hash);
        REQUIRE_FALSE(bad_obj.ok());
        CHECK(bad_obj.error().code == slash::ErrorCode::PlatformFailure);
    }

    {
        history::Settings settings;
        settings.server = "http://fake.local";
        history::RemoteOptions opts;
        opts.token_override = "tok";
        opts.transport = [&](const history::HttpCall&) -> slash::Result<history::HttpReply> {
            return history::HttpReply{200, R"({"heads":{"../escape/s1":3}})"};
        };
        auto remote = history::open_remote(settings, opts);
        REQUIRE(remote.ok());
        auto bad_heads = remote.value()->heads();
        REQUIRE_FALSE(bad_heads.ok());
        CHECK(bad_heads.error().code == slash::ErrorCode::PlatformFailure);
    }
}

namespace {

history::Settings make_shared_remote_settings(std::string server, std::string dir = "history") {
    history::Settings s;
    s.mode = history::Settings::Mode::Shared;
    s.dir = std::move(dir);
    s.server = std::move(server);
    return s;
}

std::unique_ptr<history::Recorder> open_test_recorder(const std::string& project_root,
                                                      history::Settings settings,
                                                      history::Writer writer,
                                                      history::Clock clock = {},
                                                      history::RemoteOptions remote_opts = {}) {
    history::RecorderOptions opts;
    opts.project_root = project_root;
    opts.settings = std::move(settings);
    opts.writer = std::move(writer);
    opts.clock = std::move(clock);
    opts.remote_options = std::move(remote_opts);
    auto opened = history::Recorder::open(std::move(opts));
    REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
    return std::move(opened).value();
}

void write_and_record(history::Recorder& recorder, const std::string& project_root,
                      const std::string& rel_path, const std::string& content,
                      const std::string& client = "agent",
                      const std::string& command = "file.write") {
    const std::string full = project_root + "/" + rel_path;
    std::optional<std::string> before;
    if (platform::exists(full)) {
        auto old = platform::read_file(full);
        REQUIRE(old.ok());
        before = std::move(old).value();
    }
    REQUIRE(platform::write_file(full, content).ok());
    history::EntryInput input;
    input.client = client;
    input.command = command;
    input.files.push_back({rel_path, std::move(before), content});
    auto rec = recorder.record(input);
    REQUIRE_MESSAGE(rec.ok(), (rec.ok() ? std::string() : rec.error().message));
}

}

TEST_CASE("collect_referenced_hashes extracts files, $object refs, and deduplicates") {
    const std::string h1 = slash::sha256_hex("one");
    const std::string h2 = slash::sha256_hex("two");
    const std::string h3 = slash::sha256_hex("three");
    const std::string h4 = slash::sha256_hex("four");

    const json::Value line(json::Object{
        {"files",
         json::Object{
             {"a.txt", json::Array{h1, h2}},
             {"b.txt", json::Object{{"before", h2}, {"after", h3}}},
             {"c.txt", json::Array{nullptr, "NOT-A-HASH"}},
         }},
        {"world",
         json::Object{
             {"changed",
              json::Object{
                  {"e1",
                   json::Object{
                       {"mesh",
                        json::Object{
                            {"/data",
                             json::Object{
                                 {"before", json::Object{{"$object", h3}}},
                                 {"after", json::Object{{"$object", h4}}},
                             }},
                        }},
                   }},
              }},
         }},
        {"dropped",
         json::Object{
             {"scene", "main.slash"},
             {"world", json::Object{{"$object", h1}}},
         }},
    });

    const auto hashes = history::collect_referenced_hashes(line);
    REQUIRE(hashes.size() == 4);
    CHECK(std::ranges::find(hashes, h1) != hashes.end());
    CHECK(std::ranges::find(hashes, h2) != hashes.end());
    CHECK(std::ranges::find(hashes, h3) != hashes.end());
    CHECK(std::ranges::find(hashes, h4) != hashes.end());
    CHECK(history::collect_referenced_hashes(line) == hashes);
}

TEST_CASE("two projects sync bidirectionally through a FolderRemote") {
    const TempDir root("history_sync_folder_bidir");
    const std::string remote_dir =
        std::filesystem::absolute(root.path + "/remote").generic_string();
    const std::string proj_a = root.path + "/proj_a";
    const std::string proj_b = root.path + "/proj_b";
    REQUIRE(platform::create_directories(proj_a).ok());
    REQUIRE(platform::create_directories(proj_b).ok());

    std::int64_t now_a = 1'700'000'000'000;
    std::int64_t now_b = 1'700'000'000'000;
    auto rec_a = open_test_recorder(proj_a, make_shared_remote_settings(remote_dir),
                                    {"machine-a", "sess-a"}, [&] { return now_a; });
    auto rec_b = open_test_recorder(proj_b, make_shared_remote_settings(remote_dir),
                                    {"machine-b", "sess-b"}, [&] { return now_b; });
    CHECK(rec_a->has_remote());
    CHECK(rec_b->has_remote());

    write_and_record(*rec_a, proj_a, "a.txt", "hello from A\n");
    rec_a->close_change();
    CHECK(rec_a->remote_status().error.empty());
    CHECK_FALSE(rec_a->remote_status().last_sync.empty());

    now_b += history::kScanIntervalMs + 100;
    auto apply_b = rec_b->maybe_apply_shared(true, true);
    REQUIRE_MESSAGE(apply_b.ok(), (apply_b.ok() ? std::string() : apply_b.error().message));
    CHECK(apply_b.value().applied_entries == 1);
    auto b_sees_a = platform::read_file(proj_b + "/a.txt");
    REQUIRE(b_sees_a.ok());
    CHECK(b_sees_a.value() == "hello from A\n");

    write_and_record(*rec_b, proj_b, "b.txt", "hello from B\n");
    rec_b->close_change();
    CHECK(rec_b->remote_status().error.empty());

    now_a += history::kScanIntervalMs + 100;
    auto apply_a = rec_a->maybe_apply_shared(true, true);
    REQUIRE_MESSAGE(apply_a.ok(), (apply_a.ok() ? std::string() : apply_a.error().message));
    CHECK(apply_a.value().applied_entries == 1);
    auto a_sees_b = platform::read_file(proj_a + "/b.txt");
    REQUIRE(a_sees_b.ok());
    CHECK(a_sees_b.value() == "hello from B\n");
    CHECK(platform::read_file(proj_a + "/a.txt").value() == "hello from A\n");
    CHECK(platform::read_file(proj_b + "/b.txt").value() == "hello from B\n");
}

TEST_CASE("two projects sync over HistoryServer with JSON merge and conflict resolution") {
    const TempDir root("history_sync_server_merge_conflict");
    history::HistoryServerOptions server_opts;
    server_opts.dir = root.path + "/server";
    server_opts.token = "sync-secret";
    auto server_res = history::HistoryServer::start(server_opts);
    REQUIRE(server_res.ok());
    auto server = std::move(server_res).value();

    const std::string proj_a = root.path + "/proj_a";
    const std::string proj_b = root.path + "/proj_b";
    REQUIRE(platform::create_directories(proj_a).ok());
    REQUIRE(platform::create_directories(proj_b).ok());

    const std::string base_json = R"({"a":1,"b":2,"shared":"base"})";
    REQUIRE(platform::write_file(proj_a + "/data.json", base_json).ok());
    REQUIRE(platform::write_file(proj_b + "/data.json", base_json).ok());

    history::RemoteOptions remote_opts;
    remote_opts.token_override = server->token();
    std::int64_t now_a = 1'700'000'010'000;
    std::int64_t now_b = 1'700'000'010'000;
    auto rec_a = open_test_recorder(
        proj_a, make_shared_remote_settings(server->url()), {"machine-a", "sess-a"},
        [&] { return now_a; }, remote_opts);
    auto rec_b = open_test_recorder(
        proj_b, make_shared_remote_settings(server->url()), {"machine-b", "sess-b"},
        [&] { return now_b; }, remote_opts);

    write_and_record(*rec_a, proj_a, "data.json", R"({"a":10,"b":2,"shared":"base"})");
    rec_a->close_change();
    write_and_record(*rec_b, proj_b, "data.json", R"({"a":1,"b":20,"shared":"base"})");
    rec_b->close_change();

    auto pull_a = rec_a->maybe_apply_shared(true, true);
    REQUIRE_MESSAGE(pull_a.ok(), (pull_a.ok() ? std::string() : pull_a.error().message));
    auto merged_a = json::parse(platform::read_file(proj_a + "/data.json").value());
    REQUIRE(merged_a.ok());
    CHECK(merged_a.value().find("a")->as_int() == 10);
    CHECK(merged_a.value().find("b")->as_int() == 20);
    CHECK(merged_a.value().find("shared")->as_string() == "base");

    auto pull_b = rec_b->maybe_apply_shared(true, true);
    REQUIRE_MESSAGE(pull_b.ok(), (pull_b.ok() ? std::string() : pull_b.error().message));
    auto merged_b = json::parse(platform::read_file(proj_b + "/data.json").value());
    REQUIRE(merged_b.ok());
    CHECK(merged_b.value().find("a")->as_int() == 10);
    CHECK(merged_b.value().find("b")->as_int() == 20);

    write_and_record(*rec_a, proj_a, "data.json", R"({"a":10,"b":20,"shared":"from-a"})");
    rec_a->close_change();
    write_and_record(*rec_b, proj_b, "data.json", R"({"a":10,"b":20,"shared":"from-b"})");
    rec_b->close_change();

    auto conflict_report = rec_a->maybe_apply_shared(true, true);
    REQUIRE_MESSAGE(conflict_report.ok(),
                    (conflict_report.ok() ? std::string() : conflict_report.error().message));
    auto state_a = history::load_shared_state(history::shared_state_path(proj_a));
    REQUIRE(state_a.ok());
    REQUIRE(state_a.value().conflicts.size() == 1);
    const history::SharedConflict& conflict = state_a.value().conflicts[0];

    history::ResolveChoice choice;
    choice.mode = history::ResolveChoice::Mode::Theirs;
    auto plan = history::plan_resolution(proj_a, rec_a->store(), conflict, choice);
    REQUIRE_MESSAGE(plan.ok(), (plan.ok() ? std::string() : plan.error().message));
    REQUIRE(
        platform::write_file(proj_a + "/" + plan.value().path, plan.value().content_bytes).ok());

    history::EntryInput resolve_input;
    resolve_input.client = "agent";
    resolve_input.command = "history.resolve";
    resolve_input.resolves = plan.value().resolves_ids;
    resolve_input.seen_override = plan.value().seen_override;
    resolve_input.files.push_back(
        {plan.value().path, plan.value().before_bytes, plan.value().content_bytes});
    auto res_id = rec_a->record(resolve_input);
    REQUIRE(res_id.ok());
    history::LastSet res_last;
    res_last.id = res_id.value();
    res_last.writer = rec_a->writer().key();
    res_last.n = rec_a->last_recorded()->n;
    res_last.time = rec_a->last_recorded()->time;
    res_last.view = rec_a->last_recorded()->view;
    res_last.object = plan.value().after_hash.value_or("");
    REQUIRE(history::finish_resolution(proj_a, rec_a->options().settings, conflict, res_last,
                                       plan.value().before_bytes, plan.value().content_bytes)
                .ok());
    rec_a->close_change();

    auto after_resolve_b = rec_b->maybe_apply_shared(true, true);
    REQUIRE(after_resolve_b.ok());
    auto final_b = json::parse(platform::read_file(proj_b + "/data.json").value());
    REQUIRE(final_b.ok());
    CHECK(final_b.value().find("shared")->as_string() == "from-b");
    auto final_a = json::parse(platform::read_file(proj_a + "/data.json").value());
    REQUIRE(final_a.ok());
    CHECK(final_a.value().find("shared")->as_string() == "from-b");

    server->stop();
}

TEST_CASE("sync_with_remote transfers objects before lines on both push and pull") {
    const TempDir root("history_sync_ordering");
    auto server_store = open_store(root.path + "/server");
    auto local_a = open_store(root.path + "/local_a");
    auto local_b = open_store(root.path + "/local_b");

    const std::string payload = "ordering payload bytes";
    auto h = local_a.put(payload);
    REQUIRE(h.ok());
    const json::Value entry(json::Object{
        {"id", "e1"},
        {"n", 1},
        {"time", "2026-12-21T00:00:00.000Z"},
        {"client", "agent"},
        {"change", 1},
        {"command", "file.write"},
        {"params", json::Object{}},
        {"files", json::Object{{"item.txt", json::Array{nullptr, h.value()}}}},
    });
    REQUIRE(local_a.append({"m-a", "s-a"}, entry).ok());

    std::vector<std::string> ops;
    bool local_b_had_object_before_line = false;
    bool saw_put_with_object = false;

    history::Settings settings;
    settings.server = "http://mock.local";
    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        const std::string prefix = "http://mock.local/v1/history/";
        const std::string op = call.url.substr(prefix.size());
        ops.push_back(op);
        auto req = json::parse(call.body);
        REQUIRE(req.ok());
        if (op == "put") {
            const json::Value* objs = req.value().find("objects");
            if (objs != nullptr && objs->is_object() && objs->find(h.value()) != nullptr) {
                saw_put_with_object = true;
            }
        }
        if (op == "object") {
            local_b_had_object_before_line = local_b.read_log({"m-a", "s-a"}).value().empty();
        }
        auto reply = history::answer_history_request(server_store, op, req.value());
        if (!reply) {
            return history::HttpReply{
                400, json::write(json::Value(json::Object{{"error", reply.error().message}}),
                                 json::Style::Compact)};
        }
        return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
    };

    auto remote = history::open_remote(settings, opts);
    REQUIRE(remote.ok());

    auto push_report = history::sync_with_remote(
        local_a, *remote.value(),
        {.push = true, .pull = false, .own_writer = std::nullopt, .pull_lock_path = {}});
    REQUIRE_MESSAGE(push_report.ok(),
                    (push_report.ok() ? std::string() : push_report.error().message));
    CHECK(push_report.value().pushed_lines == 1);
    CHECK(push_report.value().pushed_objects == 1);
    CHECK(saw_put_with_object);
    CHECK(server_store.has(h.value()));

    ops.clear();
    auto pull_report = history::sync_with_remote(
        local_b, *remote.value(),
        {.push = false, .pull = true, .own_writer = std::nullopt, .pull_lock_path = {}});
    REQUIRE_MESSAGE(pull_report.ok(),
                    (pull_report.ok() ? std::string() : pull_report.error().message));
    CHECK(pull_report.value().pulled_lines == 1);
    CHECK(pull_report.value().pulled_objects == 1);
    CHECK(local_b_had_object_before_line);
    CHECK(local_b.has(h.value()));
    CHECK(local_b.read_log({"m-a", "s-a"}).value().size() == 1);
    const auto lines_it = std::ranges::find(ops, "lines");
    const auto object_it = std::ranges::find(ops, "object");
    REQUIRE(lines_it != ops.end());
    REQUIRE(object_it != ops.end());
    CHECK(lines_it < object_it);
}

TEST_CASE("implicit change rollover in Recorder::record triggers background push") {
    const TempDir root("history_sync_rollover");
    const std::string remote_dir =
        std::filesystem::absolute(root.path + "/remote").generic_string();
    const std::string proj = root.path + "/proj";
    REQUIRE(platform::create_directories(proj).ok());

    std::int64_t now = 1'700'000'020'000;
    auto rec = open_test_recorder(proj, make_shared_remote_settings(remote_dir),
                                  {"machine-a", "sess-a"}, [&] { return now; });

    write_and_record(*rec, proj, "one.txt", "first\n", "agent");
    auto remote = open_folder(remote_dir);
    CHECK(remote->heads().value().empty());

    now += history::kChangeIdleMs + 50;
    write_and_record(*rec, proj, "two.txt", "second\n", "agent");
    CHECK(rec->remote_status().error.empty());
    CHECK_FALSE(rec->remote_status().last_sync.empty());
    auto heads = remote->heads();
    REQUIRE(heads.ok());
    CHECK(heads.value().at("machine-a/sess-a") == 2);

    write_and_record(*rec, proj, "three.txt", "third\n", "human");
    CHECK(remote->heads().value().at("machine-a/sess-a") == 3);
}

TEST_CASE("unreachable server is non-fatal during work and catches up on recovery") {
    const TempDir root("history_sync_unreachable_recovery");
    const std::string server_dir = root.path + "/server";
    const std::string proj = root.path + "/proj";
    REQUIRE(platform::create_directories(proj).ok());

    std::atomic<bool> online{false};
    auto server_store = open_store(server_dir);

    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.timeout_seconds = 2;
    opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        if (!online.load()) {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "connection refused");
        }
        const std::string prefix = "http://mock.local/v1/history/";
        const std::string op = call.url.substr(prefix.size());
        auto req = json::parse(call.body);
        REQUIRE(req.ok());
        auto reply = history::answer_history_request(server_store, op, req.value());
        if (!reply) {
            return history::HttpReply{
                400, json::write(json::Value(json::Object{{"error", reply.error().message}}),
                                 json::Style::Compact)};
        }
        return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
    };

    std::int64_t now = 1'700'000'030'000;
    auto rec = open_test_recorder(
        proj, make_shared_remote_settings("http://mock.local"), {"machine-a", "sess-a"},
        [&] { return now; }, opts);

    write_and_record(*rec, proj, "offline.txt", "saved offline\n");
    rec->close_change();
    CHECK_FALSE(rec->remote_status().error.empty());
    CHECK(rec->remote_status().last_sync.empty());

    now += history::kScanIntervalMs + 50;
    auto poll_offline = rec->maybe_apply_shared(true, false);
    REQUIRE(poll_offline.ok());
    CHECK_FALSE(rec->remote_status().error.empty());

    online.store(true);
    auto synced = rec->sync_remote(true, true, true, 5);
    REQUIRE_MESSAGE(synced.ok(), (synced.ok() ? std::string() : synced.error().message));
    CHECK(synced.value().pushed_lines == 1);
    CHECK(synced.value().pushed_objects == 1);
    CHECK(rec->remote_status().error.empty());
    CHECK_FALSE(rec->remote_status().last_sync.empty());
    CHECK(server_store.read_log({"machine-a", "sess-a"}).value().size() == 1);
}

TEST_CASE("sync_with_remote recovers from Conflict on put without duplicating lines") {
    const TempDir root("history_sync_conflict_retry");
    auto server_store = open_store(root.path + "/server");
    auto local_store = open_store(root.path + "/local");

    const json::Value l1 = make_entry(1, "first");
    const json::Value l2 = make_entry(2, "second");
    REQUIRE(local_store.append({"m1", "s1"}, l1).ok());
    REQUIRE(local_store.append({"m1", "s1"}, l2).ok());
    REQUIRE(server_store.append({"m1", "s1"}, l1).ok());

    int heads_calls = 0;
    int put_calls = 0;
    history::Settings settings;
    settings.server = "http://mock.local";
    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        const std::string prefix = "http://mock.local/v1/history/";
        const std::string op = call.url.substr(prefix.size());
        auto req = json::parse(call.body);
        REQUIRE(req.ok());
        if (op == "heads") {
            ++heads_calls;
            if (heads_calls == 1) {
                return history::HttpReply{200, R"({"heads":{"m1/s1":0}})"};
            }
        }
        if (op == "put") {
            ++put_calls;
        }
        auto reply = history::answer_history_request(server_store, op, req.value());
        if (!reply) {
            const int status = reply.error().code == slash::ErrorCode::Conflict ? 409 : 400;
            return history::HttpReply{
                status, json::write(json::Value(json::Object{{"error", reply.error().message}}),
                                    json::Style::Compact)};
        }
        return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
    };

    auto remote = history::open_remote(settings, opts);
    REQUIRE(remote.ok());
    auto report = history::sync_with_remote(
        local_store, *remote.value(),
        {.push = true, .pull = false, .own_writer = std::nullopt, .pull_lock_path = {}});
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? std::string() : report.error().message));
    CHECK(put_calls == 2);
    CHECK(heads_calls == 2);
    CHECK(report.value().pushed_lines == 1);
    CHECK(server_store.read_log({"m1", "s1"}).value().size() == 2);
}

TEST_CASE("sync_with_remote tolerates compacted missing object during pull") {
    const TempDir root("history_sync_compacted_pull");
    auto server_store = open_store(root.path + "/server");
    auto local_store = open_store(root.path + "/local");

    const std::string missing_hash = slash::sha256_hex("compacted away");
    const std::string live_bytes = "still here";
    auto live_hash = server_store.put(live_bytes);
    REQUIRE(live_hash.ok());

    const json::Value e1(json::Object{
        {"id", "e1"},
        {"n", 1},
        {"time", "2026-12-21T00:00:00.000Z"},
        {"client", "agent"},
        {"change", 1},
        {"command", "file.write"},
        {"params", json::Object{}},
        {"files", json::Object{{"a.txt", json::Array{nullptr, missing_hash}}}},
    });
    const json::Value e2(json::Object{
        {"id", "e2"},
        {"n", 2},
        {"time", "2026-12-21T00:00:01.000Z"},
        {"client", "agent"},
        {"change", 2},
        {"command", "file.write"},
        {"params", json::Object{}},
        {"files", json::Object{{"a.txt", json::Array{missing_hash, live_hash.value()}}}},
    });
    REQUIRE(server_store.append({"m-remote", "s-1"}, e1).ok());
    REQUIRE(server_store.append({"m-remote", "s-1"}, e2).ok());

    auto remote = open_folder(root.path + "/server");
    auto report = history::sync_with_remote(
        local_store, *remote,
        {.push = false, .pull = true, .own_writer = std::nullopt, .pull_lock_path = {}});
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? std::string() : report.error().message));
    CHECK(report.value().pulled_lines == 2);
    CHECK(report.value().pulled_objects == 1);
    CHECK_FALSE(local_store.has(missing_hash));
    CHECK(local_store.has(live_hash.value()));
    CHECK(local_store.read_log({"m-remote", "s-1"}).value().size() == 2);
}

TEST_CASE("sync_with_remote aborts pull before appending lines on corrupt or failing object") {
    const TempDir root("history_sync_pull_abort");
    auto server_store = open_store(root.path + "/server");
    auto local_store = open_store(root.path + "/local");

    const std::string bytes = "important payload";
    auto hash = server_store.put(bytes);
    REQUIRE(hash.ok());
    const json::Value entry(json::Object{
        {"id", "e1"},
        {"n", 1},
        {"time", "2026-12-21T00:00:00.000Z"},
        {"client", "agent"},
        {"change", 1},
        {"command", "file.write"},
        {"params", json::Object{}},
        {"files", json::Object{{"a.txt", json::Array{nullptr, hash.value()}}}},
    });
    REQUIRE(server_store.append({"m-remote", "s-1"}, entry).ok());

    history::Settings settings;
    settings.server = "http://mock.local";
    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        const std::string prefix = "http://mock.local/v1/history/";
        const std::string op = call.url.substr(prefix.size());
        auto req = json::parse(call.body);
        REQUIRE(req.ok());
        if (op == "object") {
            return history::HttpReply{
                200, json::write(json::Value(json::Object{
                                     {"hash", hash.value()},
                                     {"data", slash::base64_encode("corrupted bytes")},
                                 }),
                                 json::Style::Compact)};
        }
        auto reply = history::answer_history_request(server_store, op, req.value());
        return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
    };

    auto remote = history::open_remote(settings, opts);
    REQUIRE(remote.ok());
    auto report = history::sync_with_remote(
        local_store, *remote.value(),
        {.push = false, .pull = true, .own_writer = std::nullopt, .pull_lock_path = {}});
    REQUIRE_FALSE(report.ok());
    CHECK(report.error().code == slash::ErrorCode::PlatformFailure);
    CHECK_FALSE(local_store.has(hash.value()));
    CHECK(local_store.read_log({"m-remote", "s-1"}).value().empty());
}

namespace {

struct SessionHarness {
    slash::world::ComponentRegistry components;
    slash::command::Registry commands;
    std::unique_ptr<history::Recorder> recorder;
    std::unique_ptr<slash::command::Session> session;

    SessionHarness(const std::string& project_root, history::Settings settings,
                   history::Writer writer, history::Clock clock,
                   history::RemoteOptions remote_opts = {},
                   std::vector<slash::command::Capability> capabilities = {
                       slash::command::Capability::Read, slash::command::Capability::Edit,
                       slash::command::Capability::Run, slash::command::Capability::Filesystem,
                       slash::command::Capability::Build, slash::command::Capability::Network}) {
        slash::world::register_builtin_components(components);
        slash::command::register_builtin_commands(commands);
        history::RecorderOptions rec_opts;
        rec_opts.project_root = project_root;
        rec_opts.settings = std::move(settings);
        rec_opts.writer = std::move(writer);
        rec_opts.clock = std::move(clock);
        rec_opts.remote_options = std::move(remote_opts);
        auto opened = history::Recorder::open(std::move(rec_opts));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
        make_session(project_root, std::move(capabilities));
    }

    void make_session(const std::string& project_root,
                      std::vector<slash::command::Capability> capabilities = {
                          slash::command::Capability::Read, slash::command::Capability::Edit,
                          slash::command::Capability::Run, slash::command::Capability::Filesystem,
                          slash::command::Capability::Build, slash::command::Capability::Network}) {
        slash::command::SessionOptions opts;
        opts.project_root = project_root;
        opts.capture_logs = false;
        opts.history = recorder.get();
        opts.capabilities = std::move(capabilities);
        session = std::make_unique<slash::command::Session>(components, commands, std::move(opts));
        session->set_client("agent");
    }

    slash::command::Reply call(std::string_view name, std::string_view params = "{}") {
        auto parsed = json::parse(params);
        REQUIRE(parsed.ok());
        return session->call(name, parsed.value());
    }
};

void write_shared_project(const std::string& dir, const std::string& server = {}) {
    REQUIRE(platform::create_directories(dir + "/levels").ok());
    json::Object history_obj{{"mode", "shared"}, {"dir", "history"}};
    if (!server.empty()) {
        history_obj["server"] = server;
    }
    const json::Value project(json::Object{
        {"format", 1},
        {"name", "Remote sync test"},
        {"main_scene", "levels/yard.scene.json"},
        {"tick_hz", 50},
        {"version", "0.1.0"},
        {"history", json::Value(std::move(history_obj))},
    });
    REQUIRE(platform::write_file(dir + "/project.json",
                                 json::write(project, json::Style::Compact) + "\n")
                .ok());
    REQUIRE(
        platform::write_file(
            dir + "/levels/yard.scene.json",
            R"({"entities":{"floor":{"components":{"Transform2D":{"position":[0,0]}}}},"format":1})"
            "\n")
            .ok());
}

}

TEST_CASE("background push applies failure cooldown and explicit sync_remote bypasses it") {
    const TempDir root("history_sync_cooldown");
    const std::string proj = root.path + "/proj";
    REQUIRE(platform::create_directories(proj).ok());

    auto server_store = open_store(root.path + "/server");
    std::atomic<bool> online{false};
    std::atomic<int> calls{0};

    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.timeout_seconds = 10;
    opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        ++calls;
        if (!online.load()) {
            return slash::make_error(slash::ErrorCode::PlatformFailure, "connection refused");
        }
        const std::string prefix = "http://mock.local/v1/history/";
        const std::string op = call.url.substr(prefix.size());
        auto req = json::parse(call.body);
        REQUIRE(req.ok());
        auto reply = history::answer_history_request(server_store, op, req.value());
        if (!reply) {
            return history::HttpReply{
                400, json::write(json::Value(json::Object{{"error", reply.error().message}}),
                                 json::Style::Compact)};
        }
        return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
    };

    std::int64_t now = 1'700'000'100'000;
    auto rec = open_test_recorder(
        proj, make_shared_remote_settings("http://mock.local"), {"machine-a", "sess-a"},
        [&] { return now; }, opts);

    write_and_record(*rec, proj, "one.txt", "1\n");
    rec->close_change();
    const int after_first = calls.load();
    CHECK(after_first > 0);
    CHECK_FALSE(rec->remote_status().error.empty());

    now += 5'000;
    write_and_record(*rec, proj, "two.txt", "2\n");
    rec->close_change();
    CHECK(calls.load() == after_first);

    now += 11'000;
    write_and_record(*rec, proj, "three.txt", "3\n");
    rec->close_change();
    const int after_second = calls.load();
    CHECK(after_second > after_first);

    now += 20'000;
    write_and_record(*rec, proj, "four.txt", "4\n");
    rec->close_change();
    CHECK(calls.load() == after_second);

    online.store(true);
    auto explicit_sync = rec->sync_remote(true, true, true, 5);
    REQUIRE_MESSAGE(explicit_sync.ok(),
                    (explicit_sync.ok() ? std::string() : explicit_sync.error().message));
    CHECK(calls.load() > after_second);
    CHECK(rec->remote_status().error.empty());
    CHECK_FALSE(rec->remote_status().last_sync.empty());
    CHECK(server_store.read_log({"machine-a", "sess-a"}).value().size() == 4);

    online.store(false);
    const int before_reset_fail = calls.load();
    write_and_record(*rec, proj, "five.txt", "5\n");
    rec->close_change();
    const int after_reset_fail = calls.load();
    CHECK(after_reset_fail > before_reset_fail);

    now += 16'000;
    write_and_record(*rec, proj, "six.txt", "6\n");
    rec->close_change();
    CHECK(calls.load() > after_reset_fail);
}

TEST_CASE("background sync respects allow_network for HTTP without blocking folder remotes") {
    const TempDir root("history_sync_allow_network");
    const std::string http_proj = root.path + "/http_proj";
    const std::string folder_proj = root.path + "/folder_proj";
    const std::string remote_dir =
        std::filesystem::absolute(root.path + "/folder_remote").generic_string();
    REQUIRE(platform::create_directories(http_proj).ok());
    REQUIRE(platform::create_directories(folder_proj).ok());

    std::int64_t now = 1'700'000'200'000;
    history::RemoteOptions no_net;
    no_net.allow_network = false;
    no_net.token_override = "tok";
    auto http_rec = open_test_recorder(
        http_proj, make_shared_remote_settings("http://mock.local"), {"m-a", "s-a"},
        [&] { return now; }, no_net);
    write_and_record(*http_rec, http_proj, "a.txt", "hi\n");
    http_rec->close_change();
    CHECK(http_rec->remote_status().error.empty());
    auto polled = http_rec->maybe_apply_shared(true, true);
    REQUIRE(polled.ok());
    CHECK(http_rec->remote_status().error.empty());

    auto folder_rec = open_test_recorder(
        folder_proj, make_shared_remote_settings(remote_dir), {"m-b", "s-b"}, [&] { return now; },
        no_net);
    write_and_record(*folder_rec, folder_proj, "b.txt", "folder\n");
    folder_rec->close_change();
    CHECK(folder_rec->remote_status().error.empty());
    CHECK_FALSE(folder_rec->remote_status().last_sync.empty());
    auto remote = open_folder(remote_dir);
    CHECK(remote->heads().value().at("m-b/s-b") == 1);
}

TEST_CASE("two sessions sync open scene through HistoryServer via history.sync") {
    const TempDir root("history_cmd_sync_open_scene");
    history::HistoryServerOptions server_opts;
    server_opts.dir = root.path + "/server";
    server_opts.token = "secret-sync-token";
    auto server_res = history::HistoryServer::start(server_opts);
    REQUIRE(server_res.ok());
    auto server = std::move(server_res).value();

    const std::string proj_a = root.path + "/proj_a";
    const std::string proj_b = root.path + "/proj_b";
    write_shared_project(proj_a, server->url());
    write_shared_project(proj_b, server->url());

    history::RemoteOptions remote_opts;
    remote_opts.token_override = server->token();
    std::int64_t now_a = 1'700'000'300'000;
    std::int64_t now_b = 1'700'000'300'000;
    SessionHarness a(
        proj_a, make_shared_remote_settings(server->url()), {"m-a", "s-a"}, [&] { return now_a; },
        remote_opts);
    SessionHarness b(
        proj_b, make_shared_remote_settings(server->url()), {"m-b", "s-b"}, [&] { return now_b; },
        remote_opts);

    auto status_before = a.call("history.status");
    REQUIRE_MESSAGE(status_before.ok, status_before.message);
    REQUIRE(status_before.value.find("remote") != nullptr);
    REQUIRE(status_before.value.find("remote_error") != nullptr);
    REQUIRE(status_before.value.find("last_sync") != nullptr);
    CHECK(status_before.value.find("remote")->as_string() == server->url());
    CHECK(status_before.value.find("remote_error")->is_null());
    CHECK(status_before.value.find("last_sync")->is_string());

    REQUIRE(a.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);
    REQUIRE(b.call("scene.open", R"({"path":"levels/yard.scene.json"})").ok);

    now_a += 1000;
    REQUIRE(a.call("entity.create",
                   R"({"id":"crate","components":{"Transform2D":{"position":[42,17]}}})")
                .ok);
    REQUIRE(a.call("scene.save").ok);

    const std::size_t undo_before_sync = b.session->undo_labels().size();
    const auto entries_before_sync =
        b.recorder->store().read_log(b.recorder->writer()).value().size();
    const auto synced_b = b.call("history.sync");
    REQUIRE_MESSAGE(synced_b.ok, synced_b.message);
    CHECK(synced_b.value.find("pushed_lines")->as_int() == 0);
    CHECK(synced_b.value.find("pushed_objects")->as_int() == 0);
    CHECK(synced_b.value.find("pulled_lines")->as_int() >= 1);
    CHECK(synced_b.value.find("pulled_objects")->as_int() >= 1);
    CHECK(synced_b.value.find("applied_entries")->as_int() >= 1);
    CHECK(synced_b.value.find("open_conflicts")->as_int() == 0);
    CHECK(synced_b.value.find("remote")->as_string() == server->url());

    CHECK(b.session->undo_labels().size() == undo_before_sync);
    CHECK(b.recorder->store().read_log(b.recorder->writer()).value().size() == entries_before_sync);

    const auto got = b.call("entity.get", R"({"id":"crate"})");
    REQUIRE_MESSAGE(got.ok, got.message);
    const json::Value* comps = got.value.find("components");
    REQUIRE(comps != nullptr);
    const json::Value* tf = comps->find("Transform2D");
    REQUIRE(tf != nullptr);
    const json::Value* pos = tf->find("position");
    REQUIRE(pos != nullptr);
    CHECK(*pos == json::Array{42, 17});

    auto status_after = b.call("history.status");
    REQUIRE_MESSAGE(status_after.ok, status_after.message);
    CHECK(status_after.value.find("remote")->as_string() == server->url());
    CHECK(status_after.value.find("remote_error")->is_null());
    CHECK(status_after.value.find("last_sync")->is_string());
    CHECK_FALSE(status_after.value.find("last_sync")->as_string().empty());

    server->stop();
}

TEST_CASE("history.sync error handling, status remote_error clearing, and network capability") {
    const TempDir root("history_cmd_sync_errors");

    {
        const std::string off_proj = root.path + "/off";
        REQUIRE(platform::create_directories(off_proj).ok());
        slash::world::ComponentRegistry components;
        slash::world::register_builtin_components(components);
        slash::command::Registry commands;
        slash::command::register_builtin_commands(commands);
        slash::command::SessionOptions opts;
        opts.project_root = off_proj;
        opts.capture_logs = false;
        slash::command::Session session(components, commands, opts);
        auto reply = session.call("history.sync", json::Object{});
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == slash::command::code::kInvalidArgument);
    }

    {
        const std::string local_proj = root.path + "/local";
        REQUIRE(platform::create_directories(local_proj).ok());
        history::Settings local_settings;
        local_settings.mode = history::Settings::Mode::Local;
        std::int64_t now = 1'700'000'400'000;
        SessionHarness local(local_proj, local_settings, {"m-l", "s-l"}, [&] { return now; });
        auto status = local.call("history.status");
        REQUIRE(status.ok);
        CHECK(status.value.find("remote")->is_null());
        CHECK(status.value.find("remote_error")->is_null());
        CHECK(status.value.find("last_sync")->is_null());

        auto reply = local.call("history.sync");
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == slash::command::code::kInvalidArgument);
    }

    {
        const std::string unset_proj = root.path + "/unset";
        write_shared_project(unset_proj);
        std::int64_t now = 1'700'000'400'000;
        SessionHarness unset(unset_proj, make_shared_remote_settings(""), {"m-u", "s-u"},
                             [&] { return now; });
        auto reply = unset.call("history.sync");
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == slash::command::code::kInvalidArgument);
    }

    {
        const std::string no_net_proj = root.path + "/no_net";
        write_shared_project(no_net_proj, "http://127.0.0.1:1");
        std::int64_t now = 1'700'000'400'000;
        history::RemoteOptions opts;
        opts.token_override = "tok";
        SessionHarness restricted(
            no_net_proj, make_shared_remote_settings("http://127.0.0.1:1"), {"m-n", "s-n"},
            [&] { return now; }, opts,
            {slash::command::Capability::Read, slash::command::Capability::Filesystem});
        auto reply = restricted.call("history.sync");
        CHECK_FALSE(reply.ok);
        CHECK(reply.code == slash::command::code::kPermissionDenied);
    }

    {
        const std::string rec_proj = root.path + "/recovery";
        write_shared_project(rec_proj, "http://mock.local");
        auto server_store = open_store(root.path + "/recovery_server");
        std::atomic<bool> online{false};
        history::RemoteOptions opts;
        opts.token_override = "tok";
        opts.timeout_seconds = 2;
        opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
            if (!online.load()) {
                return slash::make_error(slash::ErrorCode::PlatformFailure, "server down");
            }
            const std::string prefix = "http://mock.local/v1/history/";
            const std::string op = call.url.substr(prefix.size());
            auto req = json::parse(call.body);
            REQUIRE(req.ok());
            auto reply = history::answer_history_request(server_store, op, req.value());
            if (!reply) {
                return history::HttpReply{
                    400, json::write(json::Value(json::Object{{"error", reply.error().message}}),
                                     json::Style::Compact)};
            }
            return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
        };

        std::int64_t now = 1'700'000'400'000;
        SessionHarness h(
            rec_proj, make_shared_remote_settings("http://mock.local"), {"m-r", "s-r"},
            [&] { return now; }, opts);
        write_and_record(*h.recorder, rec_proj, "offline.txt", "offline\n");
        h.recorder->close_change();

        auto failed_status = h.call("history.status");
        REQUIRE(failed_status.ok);
        CHECK(failed_status.value.find("remote")->as_string() == "http://mock.local");
        CHECK(failed_status.value.find("remote_error")->is_string());
        CHECK(failed_status.value.find("last_sync")->is_null());

        auto failed_sync = h.call("history.sync");
        CHECK_FALSE(failed_sync.ok);

        online.store(true);
        auto recovered = h.call("history.sync");
        REQUIRE_MESSAGE(recovered.ok, recovered.message);
        CHECK(recovered.value.find("pushed_lines")->as_int() == 1);
        CHECK(recovered.value.find("pushed_objects")->as_int() == 1);

        auto clean_status = h.call("history.status");
        REQUIRE(clean_status.ok);
        CHECK(clean_status.value.find("remote_error")->is_null());
        CHECK(clean_status.value.find("last_sync")->is_string());
    }
}

TEST_CASE("Session startup pulls from remote before applying shared edits") {
    const TempDir root("history_cmd_startup_pull");
    const std::string remote_dir =
        std::filesystem::absolute(root.path + "/remote").generic_string();
    const std::string proj_a = root.path + "/proj_a";
    const std::string proj_b = root.path + "/proj_b";
    write_shared_project(proj_a, remote_dir);
    write_shared_project(proj_b, remote_dir);

    std::int64_t now = 1'700'000'500'000;
    {
        SessionHarness a(proj_a, make_shared_remote_settings(remote_dir), {"m-a", "s-a"},
                         [&] { return now; });
        write_and_record(*a.recorder, proj_a, "from_a.txt", "startup pull\n");
        a.recorder->close_change();
    }

    SessionHarness b(proj_b, make_shared_remote_settings(remote_dir), {"m-b", "s-b"},
                     [&] { return now; });
    auto pulled = platform::read_file(proj_b + "/from_a.txt");
    REQUIRE(pulled.ok());
    CHECK(pulled.value() == "startup pull\n");
}

TEST_CASE("Session without Network capability skips background HTTP push and startup pull") {
    const TempDir root("history_cmd_no_network_bg");
    const std::string proj = root.path + "/proj";
    write_shared_project(proj, "http://blocked.local");

    int calls = 0;
    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.timeout_seconds = 2;
    opts.transport = [&](const history::HttpCall&) -> slash::Result<history::HttpReply> {
        ++calls;
        return history::HttpReply{200, R"({"heads":{}})"};
    };

    std::int64_t now = 1'700'000'600'000;
    const std::vector<slash::command::Capability> no_net{
        slash::command::Capability::Read,
        slash::command::Capability::Edit,
        slash::command::Capability::Filesystem,
    };
    {
        SessionHarness h(
            proj, make_shared_remote_settings("http://blocked.local"), {"m-n", "s-n"},
            [&] { return now; }, opts, no_net);
        CHECK(calls == 0);
        REQUIRE(h.call("scene.new").ok);
        REQUIRE(h.call("entity.create", R"({"id":"box"})").ok);
        REQUIRE(h.call("scene.save", R"({"path":"levels/a.scene.json"})").ok);
        h.recorder->close_change();
        CHECK(calls == 0);
        auto status = h.call("history.status");
        REQUIRE(status.ok);
        CHECK(status.value.find("remote_error")->is_null());
    }
    CHECK(calls == 0);
}

TEST_CASE("concurrent pulls into one project store do not duplicate lines or skip later entries") {
    const TempDir root("history_remote_concurrent_pull");
    const std::string server_dir = root.path + "/server";
    const std::string proj_dir = root.path + "/proj";
    write_shared_project(proj_dir, "http://sync.local");

    auto server_store_res = history::Store::open(server_dir);
    REQUIRE(server_store_res.ok());
    history::Store server_store = std::move(server_store_res).value();
    auto local_store_res = history::Store::open(proj_dir + "/history");
    REQUIRE(local_store_res.ok());
    history::Store local_store_a = std::move(local_store_res).value();
    auto local_store_b_res = history::Store::open(proj_dir + "/history");
    REQUIRE(local_store_b_res.ok());
    history::Store local_store_b = std::move(local_store_b_res).value();

    const history::Writer teammate{"m-team", "s-team"};
    auto h1 = server_store.put("line-1\n");
    auto h2 = server_store.put("line-2\n");
    REQUIRE(h1.ok());
    REQUIRE(h2.ok());
    REQUIRE(server_store.append(teammate, make_entry(1, "edit.1")).ok());
    REQUIRE(server_store.append(teammate, make_entry(2, "edit.2")).ok());

    std::mutex barrier_mu;
    std::condition_variable barrier_cv;
    int arrived = 0;
    std::mutex server_mu;

    auto make_sync_transport = [&]() -> history::HttpTransport {
        return [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
            const std::string prefix = "http://sync.local/v1/history/";
            const std::string op = call.url.substr(prefix.size());
            auto req = json::parse(call.body);
            REQUIRE(req.ok());
            json::Value reply_val;
            {
                const std::scoped_lock lock(server_mu);
                auto reply = history::answer_history_request(server_store, op, req.value());
                REQUIRE(reply.ok());
                reply_val = std::move(reply).value();
            }
            if (op == "lines") {
                std::unique_lock lock(barrier_mu);
                ++arrived;
                barrier_cv.notify_all();
                barrier_cv.wait_for(lock, std::chrono::seconds(5), [&] { return arrived >= 2; });
            }
            return history::HttpReply{200, json::write(reply_val, json::Style::Compact)};
        };
    };

    const std::string lock_path = proj_dir + "/.slash/history-state/remote.lock";
    history::Settings settings = make_shared_remote_settings("http://sync.local");
    history::RemoteOptions opts_a;
    opts_a.token_override = "tok";
    opts_a.transport = make_sync_transport();
    history::RemoteOptions opts_b;
    opts_b.token_override = "tok";
    opts_b.transport = make_sync_transport();

    auto remote_a = history::open_remote(settings, opts_a);
    auto remote_b = history::open_remote(settings, opts_b);
    REQUIRE(remote_a.ok());
    REQUIRE(remote_b.ok());

    slash::Result<history::SyncReport> res_a =
        slash::make_error(slash::ErrorCode::Unknown, "not run");
    slash::Result<history::SyncReport> res_b =
        slash::make_error(slash::ErrorCode::Unknown, "not run");
    const history::SyncOptions sync_opts{
        .push = false,
        .pull = true,
        .own_writer = history::Writer{"m-local", "s-local"},
        .pull_lock_path = lock_path,
    };

    std::thread t_a(
        [&] { res_a = history::sync_with_remote(local_store_a, *remote_a.value(), sync_opts); });
    std::thread t_b(
        [&] { res_b = history::sync_with_remote(local_store_b, *remote_b.value(), sync_opts); });
    t_a.join();
    t_b.join();

    REQUIRE_MESSAGE(res_a.ok(), (res_a.ok() ? std::string() : res_a.error().message));
    REQUIRE_MESSAGE(res_b.ok(), (res_b.ok() ? std::string() : res_b.error().message));
    CHECK(res_a.value().pulled_lines + res_b.value().pulled_lines == 2);

    auto after_concurrent = local_store_a.read_log(teammate);
    REQUIRE(after_concurrent.ok());
    CHECK(after_concurrent.value().size() == 2);

    REQUIRE(server_store.append(teammate, make_entry(3, "edit.3")).ok());
    history::RemoteOptions opts_next;
    opts_next.token_override = "tok";
    opts_next.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        const std::string prefix = "http://sync.local/v1/history/";
        const std::string op = call.url.substr(prefix.size());
        auto req = json::parse(call.body);
        REQUIRE(req.ok());
        auto reply = history::answer_history_request(server_store, op, req.value());
        REQUIRE(reply.ok());
        return history::HttpReply{200, json::write(reply.value(), json::Style::Compact)};
    };
    auto remote_next = history::open_remote(settings, opts_next);
    REQUIRE(remote_next.ok());
    auto res_next = history::sync_with_remote(local_store_a, *remote_next.value(), sync_opts);
    REQUIRE_MESSAGE(res_next.ok(), (res_next.ok() ? std::string() : res_next.error().message));
    CHECK(res_next.value().pulled_lines == 1);

    auto final_log = local_store_a.read_log(teammate);
    REQUIRE(final_log.ok());
    REQUIRE(final_log.value().size() == 3);
    CHECK(final_log.value()[2].find("n")->as_int() == 3);
}

TEST_CASE("background sync makes a single attempt without retries while explicit sync retries") {
    const TempDir root("history_remote_bg_no_retry");
    const std::string proj = root.path + "/proj";
    write_shared_project(proj, "http://retry.local");

    int calls = 0;
    history::RemoteOptions opts;
    opts.token_override = "tok";
    opts.timeout_seconds = 10;
    opts.transport = [&](const history::HttpCall& call) -> slash::Result<history::HttpReply> {
        ++calls;
        if (call.timeout_seconds <= 3) {
            CHECK(call.timeout_seconds == 3);
        }
        return history::HttpReply{503, R"({"error":{"message":"unavailable"}})"};
    };

    std::int64_t now = 1'700'000'700'000;
    auto rec = open_test_recorder(
        proj, make_shared_remote_settings("http://retry.local"), {"m-r", "s-r"},
        [&] { return now; }, opts);
    write_and_record(*rec, proj, "note.txt", "hi\n");
    rec->close_change();
    CHECK(calls == 1);

    now += 20'000;
    auto poll = rec->maybe_apply_shared(false, true, true);
    REQUIRE(poll.ok());
    CHECK(calls == 2);

    auto explicit_res = rec->sync_remote(true, true, true, 10);
    REQUIRE_FALSE(explicit_res.ok());
    CHECK(calls == 5);
}
