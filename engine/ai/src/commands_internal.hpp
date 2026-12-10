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

// Shared by the ai.* commands (commands.cpp), storyboard.review (review.cpp), l10n.translate
// (translate.cpp), npc.draft (npc_draft.cpp) and paint.draft (paint_draft.cpp).
namespace slash::ai::detail {

// The media type of an image file, from its extension: "image/png", "image/jpeg", "image/gif"
// or "image/webp", or "" for anything else.
[[nodiscard]] std::string_view media_type(std::string_view path);

// A failed reply with `code` whose message is "<path>: <message>" and whose data names the path.
[[nodiscard]] inline command::Reply failure_at(int code, const std::string& path,
                                               std::string message) {
    json::Value data;
    data["path"] = path;
    return command::Reply::failure(code, path + ": " + std::move(message), std::move(data));
}

// A failed reply for `error` whose data names the path.
[[nodiscard]] inline command::Reply failure_at(const Error& error, std::string path) {
    command::Reply reply = command::Reply::failure(error);
    reply.data["path"] = std::move(path);
    return reply;
}

// Validation errors as a list of {path, message} objects.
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

// Opens the provider that params' "role" names (the default role when it has none) from the
// project's providers.json. On failure, `failure` is the reply to return, its data naming "/role"
// when a role was given.
[[nodiscard]] Result<Opened> open_role(command::Session& session, const json::Value& params,
                                       std::optional<command::Reply>& failure);

// Copies the storyboard entries that params' "story" IDs (null for none) name into `out`. On
// failure, returns the reply to return.
[[nodiscard]] std::optional<command::Reply>
story_entries(command::Session& session, const json::Value* ids, json::Object& out);

// storyboard.review.
void register_review(command::Registry& registry);

// l10n.translate.
void register_translate(command::Registry& registry);

// npc.draft.
void register_npc_draft(command::Registry& registry);

// paint.draft.
void register_paint_draft(command::Registry& registry);

} // namespace slash::ai::detail
