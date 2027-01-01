#pragma once

#include "slash/ai/config.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json_schema.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ai::detail {

[[nodiscard]] std::string_view media_type(std::string_view path);

[[nodiscard]] inline command::Reply failure_at(int code, const std::string& path,
                                               std::string message) {
    json::Value data;
    data["path"] = path;
    return command::Reply::failure(code, path + ": " + std::move(message), std::move(data));
}

[[nodiscard]] inline command::Reply failure_at(const Error& error, std::string path) {
    command::Reply reply = command::Reply::failure(error);
    reply.data["path"] = std::move(path);
    return reply;
}

[[nodiscard]] inline json::Value errors_json(const std::vector<json::ValidationError>& errors) {
    json::Array out;
    for (const json::ValidationError& error : errors) {
        json::Value entry;
        entry["path"] = error.path;
        entry["message"] = error.message;
        out.push_back(std::move(entry));
    }
    return out;
}

[[nodiscard]] Result<Opened> open_role(command::Session& session, const json::Value& params,
                                       std::optional<command::Reply>& failure);

[[nodiscard]] std::optional<command::Reply>
story_entries(command::Session& session, const json::Value* ids, json::Object& out);

void register_review(command::Registry& registry);

void register_translate(command::Registry& registry);

void register_npc_draft(command::Registry& registry);

void register_paint_draft(command::Registry& registry);

void register_prop_draft(command::Registry& registry);

void register_character_draft(command::Registry& registry);

void register_face_review(command::Registry& registry);

}
