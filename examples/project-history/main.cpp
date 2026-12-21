
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/history.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/server.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/shared.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace history = slash::history;
namespace json = slash::json;
namespace platform = slash::platform;

void write(const std::string& root, std::string_view path, std::string_view text) {
    const std::string full = root + "/" + std::string(path);
    const std::size_t separator = full.find_last_of('/');
    (void)platform::create_directories(full.substr(0, separator));
    (void)platform::write_file(full, text);
}

std::string read_text(const std::string& root, std::string_view path) {
    auto text = platform::read_file(root + "/" + std::string(path));
    return text ? text.value() : std::string("?\n");
}

void print(const json::Value& value) {
    std::printf("%s\n", json::write(value, json::Style::Compact).c_str());
}

command::Reply invoke(command::Session& session, std::string_view name,
                      std::string_view params = "{}") {
    auto parsed = json::parse(params);
    return session.call(name, parsed.value());
}

command::Reply report(command::Session& session, std::string_view name,
                      std::string_view params = "{}") {
    const command::Reply reply = invoke(session, name, params);
    std::printf("%.*s %.*s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(params.size()), params.data());
    if (reply.ok) {
        print(reply.value);
    } else {
        std::printf("%s\n", reply.message.c_str());
        if (reply.data.is_object() && reply.data.find("conflicts") != nullptr) {
            print(reply.data);
        }
    }
    return reply;
}

void copy_tree(const std::string& from, const std::string& to) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(from, ec)) {
        if (ec) {
            break;
        }
        const auto rel = std::filesystem::relative(entry.path(), from, ec);
        if (ec) {
            break;
        }
        const std::filesystem::path target = std::filesystem::path(to) / rel;
        if (entry.is_directory()) {
            std::filesystem::create_directories(target, ec);
        } else if (entry.is_regular_file()) {
            std::filesystem::create_directories(target.parent_path(), ec);
            const bool copy = !std::filesystem::exists(target, ec) ||
                              entry.file_size(ec) > std::filesystem::file_size(target, ec);
            if (copy && !ec) {
                std::filesystem::copy_file(entry.path(), target,
                                           std::filesystem::copy_options::overwrite_existing, ec);
            }
        }
    }
}

void sync_stores(const std::string& from_root, const std::string& to_root) {
    copy_tree(from_root + "/history", to_root + "/history");
}

json::Value entity_pos(command::Session& session, std::string_view id) {
    const std::string params =
        json::write(json::Value(json::Object{{"id", std::string(id)}}), json::Style::Compact);
    const command::Reply got = invoke(session, "entity.get", params);
    const json::Value* comps = got.ok ? got.value.find("components") : nullptr;
    const json::Value* transform = comps != nullptr ? comps->find("Transform2D") : nullptr;
    const json::Value* position = transform != nullptr ? transform->find("position") : nullptr;
    return position != nullptr ? *position : json::Value();
}

}

int main() {
    constexpr std::int64_t kStart = 1795352700000;
    const std::string root = "project_history_example";
    std::filesystem::remove_all(root);
    write(
        root, "project.json",
        R"({"format": 1, "main_scene": "main.scene.json", "name": "Project history example", "tick_hz": 50, "version": "0.1.0"})");
    write(
        root, "main.scene.json",
        R"({"entities": {"door": {"components": {"Transform2D": {"position": [100, 40]}}}, "floor": {"components": {"Transform2D": {"position": [0, 200]}}}}, "format": 1})");
    write(root, "notes.txt", "first line\nsecond line\n");

    std::int64_t now = kStart;
    history::RecorderOptions options;
    options.project_root = root;
    options.writer = {"m1", "s1"};
    options.clock = [&now] { return now; };
    auto recorder = history::Recorder::open(std::move(options)).value();
    slash::world::ComponentRegistry components;
    slash::world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions session_options;
    session_options.project_root = root;
    session_options.capture_logs = false;
    session_options.history = recorder.get();
    auto session_owner = std::make_unique<command::Session>(components, commands, session_options);
    command::Session& session = *session_owner;
    session.set_client("claude-code");

    (void)invoke(session, "scene.open", R"({"path": "main.scene.json"})");
    now = kStart + 1000;
    (void)invoke(session, "entity.create",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})");
    now = kStart + 2000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [64, 180]}}})");
    now = kStart + 2500;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"rotation": 0.5}}})");
    write(root, "notes.txt", "first line\nsecond line edited\n");
    now = kStart + 6000;

    const command::Reply log = report(session, "history.log");
    if (!log.ok) {
        std::filesystem::remove_all(root);
        return 1;
    }
    const std::string first = log.value.find("changes")->as_array().front().find("id")->as_string();
    const std::string show_params =
        json::write(json::Value(json::Object{{"id", first}}), json::Style::Compact);
    (void)report(session, "history.show", show_params);
    (void)report(session, "history.status");

    const auto newest_change = [&]() -> std::string {
        const command::Reply latest = invoke(session, "history.log", R"({"limit": 1})");
        if (!latest.ok) {
            return {};
        }
        const json::Value* changes = latest.value.find("changes");
        if (changes == nullptr || changes->as_array().empty()) {
            return {};
        }
        return changes->as_array().front().find("id")->as_string();
    };

    now = kStart + 7000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [96, 180]}}})");
    const std::string middle = newest_change();
    now = kStart + 11000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [128, 180]}}})");
    (void)newest_change();

    const auto revert_params = [](const std::string& id, bool include_later) {
        json::Object params{{"id", id}};
        if (include_later) {
            params["include_later"] = true;
        }
        return json::write(json::Value(std::move(params)), json::Style::Compact);
    };
    now = kStart + 15000;
    (void)report(session, "history.revert", revert_params(middle, false));
    now = kStart + 19000;
    (void)report(session, "history.revert", revert_params(middle, true));
    now = kStart + 23000;
    const std::string revert_change = newest_change();
    const command::Reply back =
        report(session, "history.revert", revert_params(revert_change, false));

    now = kStart + 27000;
    const command::Reply taken =
        invoke(session, "history.snapshot", R"({"label": "before cleanup"})");
    bool snapshots_ok = taken.ok;
    std::printf("history.snapshot {\"label\": \"before cleanup\"}\n");
    if (taken.ok) {
        const json::Value* frame = taken.value.find("frame");
        print(json::Value(json::Object{{"id", *taken.value.find("id")},
                                       {"files", *taken.value.find("files")},
                                       {"stored", *taken.value.find("stored")},
                                       {"scene", *taken.value.find("scene")},
                                       {"unsaved", *taken.value.find("unsaved")},
                                       {"frame", frame != nullptr ? *frame : json::Value()}}));
    } else {
        std::printf("%s\n", taken.message.c_str());
    }
    const command::Reply listed = invoke(session, "history.log", R"({"snapshots": true})");
    snapshots_ok = snapshots_ok && listed.ok;
    if (listed.ok) {
        json::Array labels;
        for (const json::Value& item : listed.value.find("snapshots")->as_array()) {
            labels.emplace_back(json::string_at(item, "label"));
        }
        std::printf("history.log {\"snapshots\": true}\n");
        print(json::Value(std::move(labels)));
    }

    now = kStart + 31000;
    (void)invoke(session, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [0, 0]}}})");
    write(root, "notes.txt", "oops\n");
    now = kStart + 36000;
    const auto crate_position = [&]() {
        const command::Reply got = invoke(session, "entity.get", R"({"id": "crate"})");
        const json::Value* found = got.ok ? got.value.find("components") : nullptr;
        const json::Value* transform = found != nullptr ? found->find("Transform2D") : nullptr;
        const json::Value* position = transform != nullptr ? transform->find("position") : nullptr;
        return position != nullptr ? json::write(*position, json::Style::Compact) : std::string();
    };
    const command::Reply diff = report(session, "history.diff", R"({"from": "before cleanup"})");
    const command::Reply restored =
        report(session, "history.restore", R"({"snapshot": "before cleanup"})");
    std::printf("crate at %s, notes.txt %s", crate_position().c_str(),
                read_text(root, "notes.txt").c_str());
    const command::Reply undone = report(session, "undo");
    std::printf("crate at %s, notes.txt %s", crate_position().c_str(),
                read_text(root, "notes.txt").c_str());

    session_owner.reset();
    recorder.reset();
    now = kStart + 40000;
    history::RecorderOptions terminal_options;
    terminal_options.project_root = root;
    terminal_options.writer = {"m1", "s2"};
    terminal_options.clock = [&now] { return now; };
    auto terminal_recorder = history::Recorder::open(std::move(terminal_options)).value();
    command::SessionOptions terminal_session_options;
    terminal_session_options.project_root = root;
    terminal_session_options.capture_logs = false;
    terminal_session_options.history = terminal_recorder.get();
    command::Session terminal(components, commands, terminal_session_options);
    terminal.set_client("slash-cli");

    const slash::Result<json::Value> terminal_snapshot =
        command::snapshot_files(*terminal_recorder, "from a terminal");
    std::printf("snapshot_files \"from a terminal\"\n");
    if (terminal_snapshot.ok()) {
        print(terminal_snapshot.value());
    } else {
        std::printf("%s\n", terminal_snapshot.error().message.c_str());
    }
    now = kStart + 41000;
    write(root, "notes.txt", "scribble\n");
    now = kStart + 42000;
    const command::Reply terminal_restore =
        command::restore_project(terminal, "from a terminal", {}, false);
    std::printf("restore_project \"from a terminal\"\n");
    if (terminal_restore.ok) {
        print(terminal_restore.value);
    } else {
        std::printf("%s\n", terminal_restore.message.c_str());
    }
    std::printf("notes.txt %s", read_text(root, "notes.txt").c_str());
    const command::Reply terminal_log =
        invoke(terminal, "history.log", R"({"snapshots": true, "limit": 2})");
    if (terminal_log.ok) {
        json::Array labels;
        for (const json::Value& item : terminal_log.value.find("snapshots")->as_array()) {
            labels.emplace_back(json::string_at(item, "label"));
        }
        std::printf("history.log {\"snapshots\": true, \"limit\": 2}\n");
        print(json::Value(std::move(labels)));
    }

    const bool local_ok = back.ok && snapshots_ok && diff.ok && restored.ok && undone.ok &&
                          terminal_snapshot.ok() && terminal_restore.ok && terminal_log.ok;

    const std::string shared_a = root + "/shared_a";
    const std::string shared_b = root + "/shared_b";
    constexpr std::string_view kSharedProject =
        R"({"format": 1, "history": {"mode": "shared"}, "main_scene": "main.scene.json", "name": "Shared history example", "tick_hz": 50, "version": "0.1.0"})";
    constexpr std::string_view kSharedScene =
        R"({"entities": {"crate": {"components": {"Transform2D": {"position": [0, 20]}}}, "door": {"components": {"Transform2D": {"position": [100, 40]}}}}, "format": 1})";
    write(shared_a, "project.json", kSharedProject);
    write(shared_a, "main.scene.json", kSharedScene);
    write(shared_b, "project.json", kSharedProject);
    write(shared_b, "main.scene.json", kSharedScene);

    history::Settings shared_settings;
    shared_settings.mode = history::Settings::Mode::Shared;
    shared_settings.dir = "history";

    now = kStart + 50000;
    auto open_shared = [&](const std::string& dir, history::Writer writer,
                           std::string machine_name) {
        history::RecorderOptions opts;
        opts.project_root = dir;
        opts.settings = shared_settings;
        opts.writer = std::move(writer);
        opts.clock = [&now] { return now; };
        opts.machine_name = std::move(machine_name);
        return history::Recorder::open(std::move(opts)).value();
    };
    auto make_shared_session = [&](const std::string& dir, history::Recorder& rec) {
        command::SessionOptions opts;
        opts.project_root = dir;
        opts.capture_logs = false;
        opts.history = &rec;
        auto sess = std::make_unique<command::Session>(components, commands, opts);
        sess->set_client("agent");
        return sess;
    };

    auto rec_a = open_shared(shared_a, {"m1", "s1"}, "desk-a");
    sync_stores(shared_a, shared_b);
    auto rec_b = open_shared(shared_b, {"m2", "s2"}, "desk-b");
    auto sess_a = make_shared_session(shared_a, *rec_a);
    auto sess_b = make_shared_session(shared_b, *rec_b);

    (void)invoke(*sess_a, "scene.open", R"({"path": "main.scene.json"})");
    (void)invoke(*sess_b, "scene.open", R"({"path": "main.scene.json"})");

    now = kStart + 51000;
    (void)invoke(*sess_a, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [10, 20]}}})");
    (void)invoke(*sess_a, "scene.save");
    now = kStart + 52000;
    (void)invoke(*sess_b, "component.set",
                 R"({"id": "door", "components": {"Transform2D": {"position": [200, 40]}}})");
    (void)invoke(*sess_b, "scene.save");

    sync_stores(shared_b, shared_a);
    sync_stores(shared_a, shared_b);
    now = kStart + 53000;
    sess_a->sync_shared_history(true, true);
    sess_b->sync_shared_history(true, true);
    const command::Reply merged_status_a = invoke(*sess_a, "history.status");
    const command::Reply merged_status_b = invoke(*sess_b, "history.status");
    std::printf("shared merge non-overlapping\n");
    print(json::Value(json::Object{
        {"desk_a", json::Object{{"conflicts", merged_status_a.ok
                                                  ? *merged_status_a.value.find("open_conflicts")
                                                  : json::Value(-1)},
                                {"crate", entity_pos(*sess_a, "crate")},
                                {"door", entity_pos(*sess_a, "door")}}},
        {"desk_b", json::Object{{"conflicts", merged_status_b.ok
                                                  ? *merged_status_b.value.find("open_conflicts")
                                                  : json::Value(-1)},
                                {"crate", entity_pos(*sess_b, "crate")},
                                {"door", entity_pos(*sess_b, "door")}}}}));

    now = kStart + 55000;
    (void)invoke(*sess_a, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [50, 20]}}})");
    (void)invoke(*sess_a, "scene.save");
    now = kStart + 56000;
    (void)invoke(*sess_b, "component.set",
                 R"({"id": "crate", "components": {"Transform2D": {"position": [80, 20]}}})");
    (void)invoke(*sess_b, "scene.save");

    sync_stores(shared_b, shared_a);
    now = kStart + 57000;
    sess_a->sync_shared_history(true, true);
    std::printf("shared desk-a ");
    (void)report(*sess_a, "history.status");
    std::printf("shared desk-a ");
    const command::Reply conflicts = report(*sess_a, "history.conflicts");
    std::string cid;
    if (conflicts.ok) {
        const json::Value* list = conflicts.value.find("conflicts");
        if (list != nullptr && list->is_array() && !list->as_array().empty()) {
            cid = json::string_at(list->as_array().front(), "id");
        }
    }

    now = kStart + 58000;
    const std::string resolve_params = json::write(
        json::Value(json::Object{{"conflict", cid}, {"take", "theirs"}}), json::Style::Compact);
    std::printf("shared desk-a ");
    const command::Reply resolved = report(*sess_a, "history.resolve", resolve_params);

    sync_stores(shared_a, shared_b);
    now = kStart + 59000;
    sess_b->sync_shared_history(true, true);
    std::printf("shared converged\n");
    const command::Reply status_a = invoke(*sess_a, "history.status");
    const command::Reply status_b = invoke(*sess_b, "history.status");
    print(json::Value(json::Object{
        {"desk_a",
         json::Object{{"crate", entity_pos(*sess_a, "crate")},
                      {"open_conflicts",
                       status_a.ok ? *status_a.value.find("open_conflicts") : json::Value(-1)}}},
        {"desk_b",
         json::Object{{"crate", entity_pos(*sess_b, "crate")},
                      {"open_conflicts",
                       status_b.ok ? *status_b.value.find("open_conflicts") : json::Value(-1)}}}}));

    (void)invoke(*sess_a, "scene.new");
    const std::string corrupted =
        "<<<<<<< HEAD\n{\"bad\":1}\n=======\n{\"bad\":2}\n>>>>>>> other\n";
    write(shared_a, "main.scene.json", corrupted);
    const auto rebuilt = history::resolve_file_from_history(shared_a, rec_a->store(),
                                                            shared_settings, "main.scene.json");
    std::printf("resolve_file_from_history \"main.scene.json\"\n");
    if (rebuilt.ok()) {
        auto parsed = json::parse(read_text(shared_a, "main.scene.json"));
        const json::Value* crate_pos =
            parsed.ok()
                ? parsed.value()["entities"]["crate"]["components"]["Transform2D"].find("position")
                : nullptr;
        const json::Value* door_pos =
            parsed.ok()
                ? parsed.value()["entities"]["door"]["components"]["Transform2D"].find("position")
                : nullptr;
        print(json::Value(
            json::Object{{"conflicts", static_cast<std::int64_t>(rebuilt.value().conflicts.size())},
                         {"crate", crate_pos != nullptr ? *crate_pos : json::Value()},
                         {"door", door_pos != nullptr ? *door_pos : json::Value()},
                         {"deleted", rebuilt.value().deleted}}));
    } else {
        std::printf("%s\n", rebuilt.error().message.c_str());
    }

    sess_a.reset();
    sess_b.reset();
    rec_a.reset();
    rec_b.reset();
    auto compact_store_handle = history::Store::open(shared_a + "/history");
    const auto compacted =
        compact_store_handle.ok()
            ? history::compact_store(shared_a, compact_store_handle.value(), shared_settings,
                                     kStart + 59000, false)
            : slash::Result<history::CompactResult>(compact_store_handle.error());
    std::printf("compact_store\n");
    if (compacted.ok()) {
        print(json::Value(json::Object{{"dry_run", compacted.value().dry_run},
                                       {"kept_objects", compacted.value().kept_objects},
                                       {"removed_objects", compacted.value().removed_objects}}));
    } else {
        std::printf("%s\n", compacted.error().message.c_str());
    }

    const std::string server_dir = root + "/remote_store";
    const std::string remote_a = root + "/remote_a";
    const std::string remote_b = root + "/remote_b";
    auto server_res = history::HistoryServer::start({
        .dir = server_dir,
        .host = "127.0.0.1",
        .port = 0,
        .token = "example-token",
    });
    bool remote_ok = server_res.ok();
    if (remote_ok) {
        auto server = std::move(server_res).value();
        const std::string remote_project = json::write(
            json::Value(json::Object{
                {"format", 1},
                {"history",
                 json::Object{{"dir", "history"}, {"mode", "shared"}, {"server", server->url()}}},
                {"main_scene", "main.scene.json"},
                {"name", "Remote history example"},
                {"tick_hz", 50},
                {"version", "0.1.0"},
            }),
            json::Style::Compact);
        write(remote_a, "project.json", remote_project);
        write(remote_a, "main.scene.json", kSharedScene);
        write(remote_b, "project.json", remote_project);
        write(remote_b, "main.scene.json", kSharedScene);

        history::Settings remote_settings;
        remote_settings.mode = history::Settings::Mode::Shared;
        remote_settings.dir = "history";
        remote_settings.server = server->url();

        auto open_remote_shared = [&](const std::string& dir, history::Writer writer,
                                      std::string machine_name) {
            history::RecorderOptions opts;
            opts.project_root = dir;
            opts.settings = remote_settings;
            opts.writer = std::move(writer);
            opts.clock = [&now] { return now; };
            opts.machine_name = std::move(machine_name);
            opts.remote_options.token_override = server->token();
            return history::Recorder::open(std::move(opts)).value();
        };

        now = kStart + 60000;
        auto rrec_a = open_remote_shared(remote_a, {"m1", "s1"}, "desk-a");
        auto rrec_b = open_remote_shared(remote_b, {"m2", "s2"}, "desk-b");
        auto rsess_a = make_shared_session(remote_a, *rrec_a);
        auto rsess_b = make_shared_session(remote_b, *rrec_b);

        (void)invoke(*rsess_a, "scene.open", R"({"path": "main.scene.json"})");
        (void)invoke(*rsess_b, "scene.open", R"({"path": "main.scene.json"})");

        rrec_a->set_allow_network(false);
        now = kStart + 61000;
        (void)invoke(*rsess_a, "component.set",
                     R"({"id": "crate", "components": {"Transform2D": {"position": [30, 20]}}})");
        (void)invoke(*rsess_a, "scene.save");
        rrec_a->set_allow_network(true);

        const auto print_sync_summary = [](const char* label, const command::Reply& reply) {
            std::printf("%s\n", label);
            if (!reply.ok) {
                print(json::Value(json::Object{{"ok", false}}));
                return;
            }
            const json::Value* remote_val = reply.value.find("remote");
            const bool remote_set = remote_val != nullptr && remote_val->is_string() &&
                                    !remote_val->as_string().empty();
            print(json::Value(json::Object{
                {"applied_entries", *reply.value.find("applied_entries")},
                {"open_conflicts", *reply.value.find("open_conflicts")},
                {"pulled_lines", *reply.value.find("pulled_lines")},
                {"pulled_objects", *reply.value.find("pulled_objects")},
                {"pushed_lines", *reply.value.find("pushed_lines")},
                {"pushed_objects", *reply.value.find("pushed_objects")},
                {"remote_set", remote_set},
            }));
        };

        now = kStart + 62000;
        const command::Reply push_reply = invoke(*rsess_a, "history.sync");
        print_sync_summary("remote desk-a history.sync", push_reply);

        now = kStart + 63000;
        const command::Reply pull_reply = invoke(*rsess_b, "history.sync");
        print_sync_summary("remote desk-b history.sync", pull_reply);
        std::printf("remote desk-b crate\n");
        print(entity_pos(*rsess_b, "crate"));

        server->stop();
        now = kStart + 64000;
        const command::Reply offline_edit =
            invoke(*rsess_a, "component.set",
                   R"({"id": "crate", "components": {"Transform2D": {"position": [99, 20]}}})");
        rrec_a->close_change();
        const command::Reply offline_status = invoke(*rsess_a, "history.status");
        const json::Value* remote_err =
            offline_status.ok ? offline_status.value.find("remote_error") : nullptr;
        const json::Value* remote_url =
            offline_status.ok ? offline_status.value.find("remote") : nullptr;
        const json::Value* last_sync =
            offline_status.ok ? offline_status.value.find("last_sync") : nullptr;
        const bool error_present =
            remote_err != nullptr && remote_err->is_string() && !remote_err->as_string().empty();
        const bool remote_present =
            remote_url != nullptr && remote_url->is_string() && !remote_url->as_string().empty();
        std::printf("remote offline status\n");
        print(json::Value(json::Object{
            {"edit_ok", offline_edit.ok},
            {"last_sync", last_sync != nullptr ? *last_sync : json::Value()},
            {"remote_error_present", error_present},
            {"remote_set", remote_present},
        }));

        const command::Reply offline_sync = invoke(*rsess_a, "history.sync");
        std::printf("remote offline history.sync\n");
        print(json::Value(json::Object{{"ok", offline_sync.ok}}));

        remote_ok = push_reply.ok && pull_reply.ok && offline_edit.ok && offline_status.ok &&
                    error_present && !offline_sync.ok;
    }

    std::filesystem::remove_all(root);
    return local_ok && merged_status_a.ok && merged_status_b.ok && conflicts.ok && !cid.empty() &&
                   resolved.ok && status_a.ok && status_b.ok && rebuilt.ok() && compacted.ok() &&
                   remote_ok
               ? 0
               : 1;
}
