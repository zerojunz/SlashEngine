#include "history_fixture.hpp"

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/mcp.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace json = slash::json;
namespace command = slash::command;
namespace mcp = slash::command::mcp;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

struct Client {
    slash::world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;
    std::unique_ptr<mcp::Server> server;
    int next_id = 1;

    explicit Client(command::SessionOptions options = {}, mcp::Tools tools = mcp::Tools::Core) {
        slash::world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
        server = std::make_unique<mcp::Server>(*session, tools);
    }

    // Sends a request and returns the whole response.
    json::Value request(std::string_view method, std::string_view params = "{}") {
        json::Value message;
        message["jsonrpc"] = "2.0";
        message["id"] = next_id++;
        message["method"] = method;
        message["params"] = parse(params);
        return parse(server->handle(json::write(message, json::Style::Compact)));
    }

    json::Value result(std::string_view method, std::string_view params = "{}") {
        json::Value response = request(method, params);
        const json::Value* value = response.find("result");
        REQUIRE_MESSAGE(value != nullptr, json::write(response, json::Style::Compact));
        return *value;
    }

    json::Value call_tool(std::string_view name, std::string_view arguments = "{}") {
        return result("tools/call", R"({"name": ")" + std::string(name) + R"(", "arguments": )" +
                                        std::string(arguments) + "}");
    }
};

bool valid_tool_name(std::string_view name) {
    return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

} // namespace

TEST_CASE("tool names replace dots with underscores") {
    CHECK(mcp::tool_name("entity.create") == "entity_create");
    CHECK(mcp::tool_name("undo") == "undo");
}

TEST_CASE("initialize negotiates the protocol version and sends instructions") {
    Client client;
    const json::Value result =
        client.result("initialize", R"({"protocolVersion": "2025-06-18", "capabilities": {},
                          "clientInfo": {"name": "test", "version": "1"}})");
    CHECK(result.find("protocolVersion")->as_string() == "2025-06-18");
    CHECK(result.find("serverInfo")->find("name")->as_string() == "slashengine");
    CHECK(result.find("capabilities")->find("tools") != nullptr);
    CHECK(result.find("instructions")->as_string().find("batch") != std::string::npos);
    // The client's name is who the storyboard journal says made a change.
    CHECK(client.session->client() == "test");

    const json::Value newest = client.result("initialize", R"({"protocolVersion": "1999-01-01"})");
    CHECK(newest.find("protocolVersion")->as_string() == mcp::kProtocolVersions.front());

    CHECK(client.server->handle(R"({"jsonrpc": "2.0", "method": "notifications/initialized"})")
              .empty());
    CHECK(client.result("ping") == parse("{}"));
    CHECK(client.request("sampling/createMessage").find("error")->find("code")->as_int() ==
          command::code::kMethodNotFound);
}

TEST_CASE("with all tools, every command is listed as a tool") {
    Client client({}, mcp::Tools::All);
    const json::Value tools = *client.result("tools/list").find("tools");
    CHECK(tools.size() == client.commands.commands().size());
    bool saw_query = false;
    bool saw_create = false;
    for (const json::Value& tool : tools.as_array()) {
        const std::string& name = tool.find("name")->as_string();
        CHECK_MESSAGE(valid_tool_name(name), name);
        CHECK(tool.find("inputSchema")->find("type")->as_string() == "object");
        CHECK_FALSE(tool.find("description")->as_string().empty());
        const json::Value& annotations = *tool.find("annotations");
        if (name == "world_query") {
            saw_query = true;
            CHECK(annotations.find("readOnlyHint")->as_bool());
            CHECK_FALSE(annotations.find("openWorldHint")->as_bool());
        }
        if (name == "entity_create") {
            saw_create = true;
            CHECK_FALSE(annotations.find("readOnlyHint")->as_bool());
            CHECK_FALSE(annotations.find("destructiveHint")->as_bool());
        }
        if (name == "scene_open") {
            CHECK(annotations.find("destructiveHint")->as_bool());
        }
    }
    CHECK(saw_query);
    CHECK(saw_create);
}

namespace {

std::vector<std::string> listed_names(Client& client) {
    std::vector<std::string> names;
    const json::Value listed = client.result("tools/list");
    for (const json::Value& tool : listed.find("tools")->as_array()) {
        names.push_back(tool.find("name")->as_string());
    }
    return names;
}

bool contains(const std::vector<std::string>& names, std::string_view name) {
    return std::ranges::find(names, name) != names.end();
}

} // namespace

TEST_CASE("by default the core commands and tools_load are the tools") {
    Client client;
    const json::Value hello = client.result("initialize", "{}");
    CHECK(hello.find("capabilities")->find("tools")->find("listChanged")->as_bool());
    const std::vector<std::string> names = listed_names(client);
    // The commands here are the builtin ones; the tools add the core ones other registries
    // have (asset.search, build.check, api.search).
    std::size_t core = 0;
    for (const std::string_view name : mcp::core_commands()) {
        core += client.commands.find(name) != nullptr ? 1U : 0U;
    }
    CHECK(names.size() == core + 1);
    CHECK(mcp::core_commands().size() < 64);
    CHECK(contains(names, mcp::kLoadTool));
    CHECK(contains(names, "entity_create"));
    CHECK(contains(names, "batch"));
    CHECK_FALSE(contains(names, "audio_play"));
    // A command that isn't listed still runs by its tool name.
    const json::Value state = client.call_tool("audio_state");
    CHECK_FALSE(state.find("isError")->as_bool());
}

TEST_CASE("tools_load lists the directory and adds groups and commands as tools") {
    Client client;
    const json::Value directory = client.call_tool(mcp::kLoadTool);
    CHECK_FALSE(directory.find("isError")->as_bool());
    const json::Value& groups = *directory.find("structuredContent")->find("groups");
    CHECK(groups.find("audio") != nullptr);
    CHECK(groups.find("ui")->as_array().size() > 3);
    CHECK(client.server->take_notifications().empty());

    const json::Value loaded =
        client.call_tool(mcp::kLoadTool, R"({"groups": ["audio"], "commands": ["light_sample"]})");
    CHECK_FALSE(loaded.find("isError")->as_bool());
    const json::Value& tools = *loaded.find("structuredContent")->find("tools");
    bool saw_play = false;
    for (const json::Value& tool : tools.as_array()) {
        CHECK(tool.find("inputSchema") != nullptr);
        saw_play = saw_play || tool.find("name")->as_string() == "audio_play";
    }
    CHECK(saw_play);
    const std::vector<std::string> notifications = client.server->take_notifications();
    REQUIRE(notifications.size() == 1);
    CHECK(parse(notifications.front()).find("method")->as_string() ==
          "notifications/tools/list_changed");
    const std::vector<std::string> names = listed_names(client);
    CHECK(contains(names, "audio_play"));
    CHECK(contains(names, "light_sample"));
    CHECK_FALSE(contains(names, "ui_press"));

    // Loading what is already a tool changes nothing, so no notification.
    CHECK_FALSE(client.call_tool(mcp::kLoadTool, R"({"commands": ["audio.play", "batch"]})")
                    .find("isError")
                    ->as_bool());
    CHECK(client.server->take_notifications().empty());
}

TEST_CASE("tools_load names what it doesn't know") {
    Client client;
    const json::Value wrong = client.call_tool(mcp::kLoadTool, R"({"groups": ["audoi"]})");
    CHECK(wrong.find("isError")->as_bool());
    const json::Value error =
        parse(wrong.find("content")->as_array().front().find("text")->as_string());
    CHECK(error.find("error")->find("message")->as_string().find("\"audio\"") != std::string::npos);
    CHECK(*error.find("error")->find("data") == parse(R"({"path": "/groups/0"})"));
    CHECK(client.call_tool(mcp::kLoadTool, R"({"tools": []})").find("isError")->as_bool());
    CHECK(client.server->take_notifications().empty());
}

TEST_CASE("--tools reads core and all") {
    CHECK(mcp::parse_tools("core").value() == mcp::Tools::Core);
    CHECK(mcp::parse_tools("all").value() == mcp::Tools::All);
    CHECK_FALSE(mcp::parse_tools("some").ok());
    Client client({}, mcp::Tools::All);
    CHECK_FALSE(contains(listed_names(client), mcp::kLoadTool));
    CHECK_FALSE(client.result("initialize", "{}")
                    .find("capabilities")
                    ->find("tools")
                    ->find("listChanged")
                    ->as_bool());
}

TEST_CASE("tools/call runs the command and returns text and structured content") {
    Client client;
    const json::Value created =
        client.call_tool("entity_create", R"({"id": "player", "components": {"Transform2D": {}}})");
    CHECK_FALSE(created.find("isError")->as_bool());
    CHECK(*created.find("structuredContent") == parse(R"({"id": "player"})"));
    const json::Value& content = created.find("content")->as_array().front();
    CHECK(content.find("type")->as_string() == "text");
    CHECK(parse(content.find("text")->as_string()) == parse(R"({"id": "player"})"));

    // Leaving out arguments counts as an empty object.
    const json::Value described = client.result("tools/call", R"({"name": "engine_describe"})");
    CHECK_FALSE(described.find("isError")->as_bool());

    // A command's old tool name still runs it.
    const json::Value old = client.call_tool("csg_get", R"({"id": "player"})");
    CHECK(old.find("isError")->as_bool());
    CHECK(old.find("content")->as_array().front().find("text")->as_string().find(
              "has no CSG shape") != std::string::npos);
}

TEST_CASE("a frame.capture image goes to the model as an image block") {
    Client client;
    const json::Value captured =
        client.call_tool("frame_capture", R"({"image": true, "scale": 0.05})");
    CHECK_FALSE(captured.find("isError")->as_bool());
    const json::Array& content = captured.find("content")->as_array();
    REQUIRE(content.size() == 2);
    const json::Value text = parse(content[0].find("text")->as_string());
    CHECK(text == parse(R"({"width": 64, "height": 36, "drawn": {}})"));
    CHECK(content[1].find("type")->as_string() == "image");
    CHECK(content[1].find("mimeType")->as_string() == "image/png");
    CHECK(content[1].find("data")->as_string().starts_with("iVBORw0KGgo"));
    CHECK(*captured.find("structuredContent") == text);
}

TEST_CASE("MCP sends a snapshot's frame as an image") {
    history_fixture::HistorySession run("mcp_snapshot_frame");
    REQUIRE(run.call("entity.create", R"({"id": "crate"})").ok);
    *run.now += 1000;
    REQUIRE(run.call("history.snapshot", R"({"label": "one"})").ok);
    mcp::Server server(*run.session, mcp::Tools::All);
    json::Value message;
    message["jsonrpc"] = "2.0";
    message["id"] = 1;
    message["method"] = "tools/call";
    message["params"] =
        parse(R"({"name": "history_show", "arguments": {"snapshot": "one", "frame": true}})");
    const json::Value response = parse(server.handle(json::write(message, json::Style::Compact)));
    const json::Value* result = response.find("result");
    REQUIRE_MESSAGE(result != nullptr, json::write(response, json::Style::Compact));
    CHECK_FALSE(result->find("isError")->as_bool());
    const json::Array& content = result->find("content")->as_array();
    REQUIRE(content.size() == 2);
    const json::Value text = parse(content[0].find("text")->as_string());
    CHECK(text.find("png") == nullptr);
    CHECK(text.find("frame")->find("width")->as_int() == 480);
    CHECK(content[1].find("type")->as_string() == "image");
    CHECK(content[1].find("mimeType")->as_string() == "image/png");
    CHECK(content[1].find("data")->as_string().starts_with("iVBORw0KGgo"));
}

TEST_CASE("tool failures are results the model can read") {
    Client client;
    const json::Value failed = client.call_tool("entity_get", R"({"id": "ghost"})");
    CHECK(failed.find("isError")->as_bool());
    CHECK(failed.find("structuredContent") == nullptr);
    const json::Value error =
        *parse(failed.find("content")->as_array().front().find("text")->as_string()).find("error");
    CHECK(error.find("code")->as_int() == command::code::kNotFound);
    CHECK(error.find("data")->find("path")->as_string() == "/id");

    // Unknown tools are protocol errors, with a hint.
    const json::Value unknown = client.request("tools/call", R"({"name": "entity_creat"})");
    CHECK(unknown.find("error")->find("code")->as_int() == command::code::kInvalidParams);
    CHECK(unknown.find("error")->find("message")->as_string().find("entity_create") !=
          std::string::npos);
}

TEST_CASE("capabilities apply to tools") {
    command::SessionOptions options;
    options.capabilities = {command::Capability::Read};
    Client client(options);
    const json::Value denied = client.call_tool("entity_create");
    CHECK(denied.find("isError")->as_bool());
}

TEST_CASE("the scene, schema and logs are resources") {
    Client client;
    client.call_tool("entity_create", R"({"id": "player"})");
    const json::Value resources = *client.result("resources/list").find("resources");
    CHECK(resources.size() == 3);

    const json::Value scene = client.result("resources/read", R"({"uri": "slash://scene"})");
    const json::Value& content = scene.find("contents")->as_array().front();
    CHECK(content.find("uri")->as_string() == "slash://scene");
    CHECK(parse(content.find("text")->as_string()) ==
          parse(R"({"entities": {"player": {}}, "format": 1})"));

    const json::Value schema =
        client.result("resources/read", R"({"uri": "slash://schema/scene"})");
    CHECK(parse(schema.find("contents")->as_array().front().find("text")->as_string())
              .find("$defs") != nullptr);

    const json::Value missing = client.request("resources/read", R"({"uri": "slash://nope"})");
    CHECK(missing.find("error")->find("code")->as_int() == -32002);
    CHECK(client.result("resources/templates/list").find("resourceTemplates")->size() == 0);
}
