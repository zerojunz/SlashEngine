#include "commands_internal.hpp"

#include "slash/ai/config.hpp"
#include "slash/ai/provider.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/world/character.hpp"
#include "slash/world/ragdoll.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ai::detail {
namespace {

using command::Capability;
using command::Reply;
using command::Session;
using json::property;

constexpr std::int64_t kDefaultAttempts = 2;
constexpr std::int64_t kMaxAttempts = 4;
constexpr std::size_t kMaxStory = 16;

constexpr std::string_view kInstructions =
    "You adjust the visual look of a .character.json recipe using a JSON Merge Patch "
    "(RFC 7396: https://www.rfc-editor.org/rfc/rfc7396). Reply with one JSON object and "
    "nothing else. Only these look fields may appear in the patch: body.skin, hair.color, "
    "face.eyes, face.lips, face.brows.color, face.marks, and clothing (an array of the exact "
    "same length as the base recipe where only color and material may change; copy every other "
    "garment field such as kind, length, loose and cloth unchanged). Colors are [r, g, b] or "
    "[r, g, b, a] arrays of numbers from 0 to 1. Never change height, build, proportions, hair "
    "style, face shape, format, name, role or props.";

std::string escape_pointer(std::string_view key) {
    std::string out;
    out.reserve(key.size());
    for (const char c : key) {
        if (c == '~') {
            out += "~0";
        } else if (c == '/') {
            out += "~1";
        } else {
            out += c;
        }
    }
    return out;
}

void validate_clothing_patch(const json::Value& base_doc, const json::Value& value,
                             std::vector<json::ValidationError>& problems) {
    const json::Value* base_clothing = base_doc.find("clothing");
    const std::size_t base_count =
        (base_clothing != nullptr && base_clothing->is_array()) ? base_clothing->size() : 0;
    if (!value.is_array()) {
        problems.push_back({"/clothing", "clothing must be an array"});
        return;
    }
    if (value.size() != base_count) {
        problems.push_back({"/clothing", "clothing must keep the same " +
                                             std::to_string(base_count) + " garment(s), got " +
                                             std::to_string(value.size())});
        return;
    }
    for (std::size_t i = 0; i < base_count; ++i) {
        const std::string item_ptr = "/clothing/" + std::to_string(i);
        const json::Value& base_item = base_clothing->as_array()[i];
        const json::Value& patch_item = value.as_array()[i];
        if (!patch_item.is_object()) {
            problems.push_back({item_ptr, "expected a garment object"});
            continue;
        }
        if (!base_item.is_object()) {
            continue;
        }
        for (const auto& [key, base_val] : base_item.as_object()) {
            if (key == "color" || key == "material") {
                continue;
            }
            const json::Value* patch_val = patch_item.find(key);
            if (patch_val == nullptr || !(*patch_val == base_val)) {
                problems.push_back({item_ptr + "/" + escape_pointer(key),
                                    "garment field \"" + key + "\" must match the base recipe"});
            }
        }
        for (const auto& [key, patch_val] : patch_item.as_object()) {
            (void)patch_val;
            if (key == "color" || key == "material") {
                continue;
            }
            if (base_item.find(key) == nullptr) {
                problems.push_back({item_ptr + "/" + escape_pointer(key),
                                    "garment field \"" + key + "\" cannot be added"});
            }
        }
    }
}

std::vector<json::ValidationError> validate_look_patch(const json::Value& base_doc,
                                                       const json::Value& patch) {
    std::vector<json::ValidationError> problems;
    if (!patch.is_object()) {
        problems.push_back({"", "expected a JSON object merge patch"});
        return problems;
    }
    for (const auto& [key, value] : patch.as_object()) {
        if (key == "body") {
            if (!value.is_object()) {
                problems.push_back({"/body", "body must be an object"});
                continue;
            }
            for (const auto& [body_key, body_val] : value.as_object()) {
                (void)body_val;
                if (body_key != "skin") {
                    problems.push_back(
                        {"/body/" + escape_pointer(body_key), "only body.skin may be changed"});
                }
            }
        } else if (key == "hair") {
            if (!value.is_object()) {
                problems.push_back({"/hair", "hair must be an object"});
                continue;
            }
            for (const auto& [hair_key, hair_val] : value.as_object()) {
                (void)hair_val;
                if (hair_key != "color") {
                    problems.push_back(
                        {"/hair/" + escape_pointer(hair_key), "only hair.color may be changed"});
                }
            }
        } else if (key == "face") {
            if (!value.is_object()) {
                problems.push_back({"/face", "face must be an object"});
                continue;
            }
            for (const auto& [face_key, face_val] : value.as_object()) {
                if (face_key == "brows") {
                    if (!face_val.is_object()) {
                        problems.push_back({"/face/brows", "face.brows must be an object"});
                        continue;
                    }
                    for (const auto& [brow_key, brow_val] : face_val.as_object()) {
                        (void)brow_val;
                        if (brow_key != "color") {
                            problems.push_back({"/face/brows/" + escape_pointer(brow_key),
                                                "only face.brows.color may be changed"});
                        }
                    }
                } else if (face_key != "eyes" && face_key != "lips" && face_key != "marks") {
                    problems.push_back(
                        {"/face/" + escape_pointer(face_key),
                         "only face.eyes, face.lips, face.brows.color and face.marks may be "
                         "changed"});
                }
            }
        } else if (key == "clothing") {
            validate_clothing_patch(base_doc, value, problems);
        } else {
            problems.push_back({"/" + escape_pointer(key),
                                "field \"" + key + "\" cannot be changed by character.draft"});
        }
    }
    return problems;
}

std::vector<json::ValidationError> check_errors_from_reply(const Reply& reply,
                                                           std::string_view recipe) {
    std::vector<json::ValidationError> out;
    if (!reply.ok) {
        std::string at;
        if (const json::Value* pointer = reply.data.find("path");
            pointer != nullptr && pointer->is_string()) {
            at = pointer->as_string();
        }
        out.push_back({std::move(at), reply.message});
        return out;
    }
    const json::Value* errors = reply.value.find("errors");
    if (errors == nullptr || !errors->is_array()) {
        return out;
    }
    for (const json::Value& item : errors->as_array()) {
        const json::Value* path = item.find("path");
        const json::Value* message = item.find("message");
        const json::Value* file = item.find("file");
        std::string text =
            message != nullptr && message->is_string() ? message->as_string() : "check failed";
        if (file != nullptr && file->is_string() && file->as_string() != recipe) {
            std::string prefixed = file->as_string();
            prefixed += ": ";
            prefixed += text;
            text = std::move(prefixed);
        }
        out.push_back({path != nullptr && path->is_string() ? path->as_string() : std::string(),
                       std::move(text)});
    }
    return out;
}

Reply character_draft(Session& session, const json::Value& params) {
    const std::string& recipe = params.find("recipe")->as_string();
    if (!world::is_character_path(recipe)) {
        return failure_at(command::code::kInvalidParams, "/recipe",
                          "\"" + recipe + "\" is not a .character.json file");
    }

    auto existing = session.read_project_file(recipe);
    if (!existing) {
        return failure_at(existing.error(), "/recipe");
    }
    const std::optional<std::string>& current = existing.value();
    if (!current) {
        return failure_at(command::code::kNotFound, "/recipe", "no file \"" + recipe + "\"");
    }
    const std::string before = *current;

    auto parsed_base = json::parse(before);
    if (!parsed_base || !parsed_base.value().is_object()) {
        return failure_at(command::code::kInvalidParams, "/recipe",
                          parsed_base ? "expected a JSON object character recipe"
                                      : parsed_base.error().message);
    }
    const json::Value base_doc = std::move(parsed_base).value();

    const world::FileReader read = [&session](std::string_view file) -> Result<std::string> {
        auto text = session.read_project_file(file);
        if (!text) {
            return text.error();
        }
        if (!text.value()) {
            return make_error(ErrorCode::NotFound, "no file \"" + std::string(file) + "\"");
        }
        return *text.value();
    };
    auto resolved_base = world::resolve_character(base_doc, read);
    if (!resolved_base) {
        return failure_at(resolved_base.error(), "/recipe");
    }

    json::Object story;
    if (auto failed = story_entries(session, params.find("story"), story)) {
        return std::move(*failed);
    }

    std::string prompt = "The look brief: " + params.find("brief")->as_string() + "\n";
    prompt += "\nCurrent character recipe (" + recipe + "):\n" +
              json::write(base_doc, json::Style::Compact) + "\n";
    if (!(resolved_base.value() == base_doc)) {
        prompt += "\nResolved character recipe:\n" +
                  json::write(resolved_base.value(), json::Style::Compact) + "\n";
    }
    if (!story.empty()) {
        prompt += "\nThe storyboard's entries about it:\n" +
                  json::write(json::Value(std::move(story)), json::Style::Compact) + "\n";
    }

    std::optional<Reply> failure;
    auto opened = open_role(session, params, failure);
    if (failure) {
        return *failure;
    }

    const std::int64_t attempts =
        params.find("attempts") != nullptr ? params.find("attempts")->as_int() : kDefaultAttempts;
    Request request;
    request.messages.push_back({.role = Role::System, .text = std::string(kInstructions)});
    request.messages.push_back({.role = Role::User, .text = std::move(prompt)});

    json::Value usage;
    usage["input_tokens"] = 0;
    usage["output_tokens"] = 0;
    std::string model_name = opened.value().model;
    bool replayed = true;
    std::vector<json::ValidationError> problems;
    std::optional<json::Value> accepted_patch;
    std::string accepted_text;
    std::int64_t made = 0;

    while (made < attempts) {
        ++made;
        auto response = opened.value().provider->complete(request);
        if (!response) {
            return Reply::failure(response.error());
        }
        usage["input_tokens"] =
            usage.find("input_tokens")->as_int() + response.value().usage.input_tokens;
        usage["output_tokens"] =
            usage.find("output_tokens")->as_int() + response.value().usage.output_tokens;
        if (!response.value().model.empty()) {
            model_name = response.value().model;
        }
        replayed = replayed && response.value().replayed;
        problems.clear();

        auto parsed_patch = parse_output(response.value().message.text,
                                         json::Value(json::Object{{"type", "object"}}));
        if (!parsed_patch) {
            problems = {{"", parsed_patch.error().message}};
        } else {
            json::Value patch = std::move(parsed_patch).value();
            problems = validate_look_patch(resolved_base.value(), patch);
            if (problems.empty()) {
                const json::Value merged = world::merge_patch(base_doc, patch);
                problems = world::validate_character(merged);
                if (problems.empty()) {
                    auto parsed_character = world::parse_character(merged, read);
                    if (!parsed_character) {
                        problems = {{"", parsed_character.error().message}};
                    } else {
                        std::string merged_text = json::write(merged);
                        command::SessionOptions scratch_options = session.options();
                        scratch_options.capture_logs = false;
                        scratch_options.write_files = false;
                        scratch_options.journal = nullptr;
                        scratch_options.history = nullptr;
                        scratch_options.capabilities = {Capability::Read, Capability::Edit,
                                                        Capability::Filesystem};
                        for (auto& [path, text] : session.staged_texts()) {
                            scratch_options.files.insert_or_assign(path, std::move(text));
                        }
                        scratch_options.files.insert_or_assign(recipe, merged_text);
                        Session scratch(session.components(), session.commands(),
                                        std::move(scratch_options));
                        json::Value check_params;
                        check_params["paths"] = json::Array{recipe};
                        const Reply checked = scratch.call("character.check", check_params);
                        problems = check_errors_from_reply(checked, recipe);
                        if (problems.empty()) {
                            accepted_patch = std::move(patch);
                            accepted_text = std::move(merged_text);
                            break;
                        }
                    }
                }
            }
        }

        request.messages.push_back(std::move(response.value().message));
        request.messages.push_back(
            {.role = Role::User,
             .text = "That patch has these problems, each at its JSON Pointer:\n" +
                     json::write(errors_json(problems), json::Style::Compact) +
                     "\nReply with the whole merge patch, fixed."});
    }

    json::Value out;
    out["recipe"] = recipe;
    out["attempts"] = made;
    out["model"] = model_name;
    out["usage"] = std::move(usage);
    if (replayed) {
        out["replayed"] = true;
    }
    if (!accepted_patch) {
        std::string message = "the model's character look patch still has problems after " +
                              std::to_string(made) + " attempt" + (made == 1 ? "" : "s");
        if (!problems.empty()) {
            const json::ValidationError& first = problems.front();
            if (!first.path.empty()) {
                message += " (" + first.path + ": " + first.message + ")";
                out["path"] = first.path;
            } else {
                message += " (" + first.message + ")";
            }
        }
        out["problems"] = errors_json(problems);
        Reply reply = Reply::failure(command::code::kInvalidParams, std::move(message));
        reply.data = std::move(out);
        return reply;
    }
    if (auto staged = session.stage_file(recipe, accepted_text); !staged) {
        return Reply::failure(staged.error());
    }
    session.add_undo_file(recipe, std::optional<std::string>(before),
                          std::optional<std::string>(std::move(accepted_text)));
    out["patch"] = std::move(*accepted_patch);
    return Reply::success(std::move(out));
}

}

void register_character_draft(command::Registry& registry) {
    json::Value recipe = property("string", "The .character.json recipe to edit.");
    recipe["minLength"] = 1;
    json::Value brief = property("string", "What the character's look changes should be.");
    brief["minLength"] = 1;
    json::Value story = property("array", "Storyboard entry IDs about it, sent to the model "
                                          "whole.");
    story["items"]["type"] = "string";
    story["maxItems"] = static_cast<std::int64_t>(kMaxStory);
    json::Value attempts = property("integer", "Drafts the model may make, each after hearing "
                                               "the last one's problems. Default 2.");
    attempts["minimum"] = 1;
    attempts["maximum"] = kMaxAttempts;

    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["required"] = json::Array{"recipe", "brief"};
    schema["properties"] = json::Object{
        {"recipe", std::move(recipe)},
        {"brief", std::move(brief)},
        {"role", property("string", "A role or provider from providers.json. Default: the "
                                    "\"default\" role, or the only provider.")},
        {"attempts", std::move(attempts)},
        {"story", std::move(story)},
    };
    registry.add({
        .name = "character.draft",
        .description = "Has a model from providers.json draft a look-only JSON Merge Patch for "
                       "a .character.json recipe (body.skin, hair.color, face.eyes, face.lips, "
                       "face.brows.color, face.marks, and clothing color/material), validating "
                       "with world::parse_character and character.check in a scratch session.",
        .capabilities = {Capability::Read, Capability::Edit, Capability::Filesystem,
                         Capability::Network},
        .effect = command::Effect::Edit,
        .params = std::move(schema),
        .handler = character_draft,
    });
}

}
