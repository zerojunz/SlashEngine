#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A Model Context Protocol server (https://modelcontextprotocol.io) over a session, so Claude
namespace slash::command {
class Session;
}

namespace slash::command::mcp {

inline constexpr std::array<std::string_view, 4> kProtocolVersions{"2025-11-25", "2025-06-18",
                                                                   "2025-03-26", "2024-11-05"};

[[nodiscard]] std::string tool_name(std::string_view command);

[[nodiscard]] std::string_view instructions();

enum class Tools : std::uint8_t {
    Core,
    All,
    Watch,
};

[[nodiscard]] std::span<const std::string_view> core_commands();

inline constexpr std::string_view kLoadTool = "tools_load";

[[nodiscard]] std::span<const std::string_view> watch_commands();

[[nodiscard]] Result<Tools> parse_tools(std::string_view text);

class Server {
public:
    explicit Server(Session& session, Tools tools = Tools::Core);

    [[nodiscard]] std::string handle(std::string_view message);

    [[nodiscard]] Reply dispatch(std::string_view method, const json::Value& params);

    [[nodiscard]] std::vector<std::string> take_notifications();

private:
    [[nodiscard]] Reply initialize(const json::Value& params) const;
    [[nodiscard]] Reply list_tools() const;
    [[nodiscard]] Reply call_tool(const json::Value& params);
    [[nodiscard]] Reply load_tools(const json::Value& arguments);
    [[nodiscard]] json::Value definition(const std::string& name, const Command& command) const;
    [[nodiscard]] bool offered(const Command& command) const;
    [[nodiscard]] static Reply list_resources();
    [[nodiscard]] Reply read_resource(const json::Value& params);

    Session* session_;
    Tools offered_;
    std::set<std::string, std::less<>> loaded_;
    std::vector<std::string> notifications_;
    std::map<std::string, const Command*, std::less<>> tools_;
};

}
