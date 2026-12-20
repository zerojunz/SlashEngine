#include "commands_internal.hpp"

#include "slash/ai/config.hpp"
#include "slash/ai/provider.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/prop.hpp"
#include "slash/scene3d/recipe.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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
constexpr std::string_view kKindFolder = "props/kinds/";
constexpr std::string_view kRecipeSuffix = ".model.json";

constexpr std::string_view kInstructions =
    "You write .model.json prop recipes for a 3D game engine. Reply with one JSON object "
    "containing a non-empty \"parts\" array and optional \"parameters\", \"materials\" and "
    "\"points\" fields matching the schema, and nothing else. Place the prop resting on y = 0, "
    "keep parts few and clearly named, and use only valid fields from the schema.";

bool is_kind_name(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, [](unsigned char c) {
        return (c < 0x80U) && (std::isalnum(c) != 0 || c == '_' || c == '-');
    });
}

json::Value example_recipe(const json::Value& recipe) {
    json::Value copy = recipe;
    if (copy.is_object()) {
        copy.as_object().erase("prop");
        copy.as_object().erase("checks");
        copy.as_object().erase("variants");
    }
    return copy;
}

std::vector<const scene3d::PropKind*> pick_examples(std::span<const scene3d::PropKind> kinds) {
    std::vector<const scene3d::PropKind*> chosen;
    for (const std::string_view wanted : {"crate", "stool"}) {
        for (const scene3d::PropKind& kind : kinds) {
            if (kind.name == wanted) {
                chosen.push_back(&kind);
                break;
            }
        }
    }
    for (const scene3d::PropKind& kind : kinds) {
        if (chosen.size() >= 2) {
            break;
        }
        if (std::ranges::find(chosen, &kind) == chosen.end()) {
            chosen.push_back(&kind);
        }
    }
    return chosen;
}

Result<std::optional<scene3d::PropKind>> find_kind(Session& session, const std::string& name) {
    if (is_kind_name(name)) {
        const std::string path = std::string(kKindFolder) + name + std::string(kRecipeSuffix);
        auto text = session.read_project_file(path);
        if (!text) {
            return text.error();
        }
        if (const std::optional<std::string>& contents = text.value(); contents) {
            auto doc = json::parse(*contents);
            if (!doc) {
                return make_error(ErrorCode::InvalidArgument, path + ": " + doc.error().message);
            }
            auto kind = scene3d::parse_prop_kind(name, doc.value());
            if (!kind) {
                return make_error(ErrorCode::InvalidArgument, path + ": " + kind.error().message);
            }
            return std::optional<scene3d::PropKind>{std::move(kind).value()};
        }
        for (const scene3d::PropKind& builtin : scene3d::builtin_prop_kinds()) {
            if (builtin.name == name) {
                return std::optional<scene3d::PropKind>{builtin};
            }
        }
    }
    std::vector<std::string> known;
    for (const scene3d::PropKind& builtin : scene3d::builtin_prop_kinds()) {
        known.push_back(builtin.name);
    }
    std::string message = "no prop kind \"" + name + "\"";
    if (const std::string_view hint = closest_match(name, known); !hint.empty()) {
        message += "; did you mean \"" + std::string(hint) + "\"?";
    }
    return make_error(ErrorCode::NotFound, std::move(message));
}

std::vector<json::ValidationError> problems_from_reply(const Reply& reply) {
    std::vector<json::ValidationError> out;
    if (const json::Value* errors = reply.data.find("errors");
        errors != nullptr && errors->is_array() && !errors->as_array().empty()) {
        for (const json::Value& item : errors->as_array()) {
            const json::Value* path = item.find("path");
            const json::Value* message = item.find("message");
            out.push_back({path != nullptr && path->is_string() ? path->as_string() : std::string(),
                           message != nullptr && message->is_string() ? message->as_string()
                                                                      : reply.message});
        }
        return out;
    }
    std::string at;
    if (const json::Value* pointer = reply.data.find("path");
        pointer != nullptr && pointer->is_string()) {
        at = pointer->as_string();
    }
    out.push_back({std::move(at), reply.message});
    return out;
}

Reply prop_draft(Session& session, const json::Value& params) {
    json::Object story;
    if (auto failed = story_entries(session, params.find("story"), story)) {
        return std::move(*failed);
    }

    std::optional<scene3d::PropKind> starting_kind;
    if (const json::Value* kind_param = params.find("kind"); kind_param != nullptr) {
        auto found = find_kind(session, kind_param->as_string());
        if (!found) {
            return failure_at(found.error(), "/kind");
        }
        starting_kind = std::move(found).value();
    }

    std::string prompt = "The prop: " + params.find("brief")->as_string() + "\n";
    if (starting_kind) {
        prompt += "\nStarting kind (" + starting_kind->name + "):\n" +
                  json::write(example_recipe(starting_kind->recipe), json::Style::Compact) + "\n";
    }
    const std::vector<const scene3d::PropKind*> examples =
        pick_examples(scene3d::builtin_prop_kinds());
    if (!examples.empty()) {
        prompt += "\nExample prop recipes:\n";
        for (const scene3d::PropKind* example : examples) {
            prompt += example->name + ": " +
                      json::write(example_recipe(example->recipe), json::Style::Compact) + "\n";
        }
    }
    if (!story.empty()) {
        prompt += "\nThe storyboard's entries about it:\n" +
                  json::write(json::Value(std::move(story)), json::Style::Compact) + "\n";
    }
    prompt += "\nThe recipe's JSON Schema:\n" +
              json::write(scene3d::model_recipe_schema(), json::Style::Compact) + "\n";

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
    std::optional<json::Value> accepted;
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

        auto parsed = parse_output(response.value().message.text,
                                   json::Value(json::Object{{"type", "object"}}));
        if (!parsed) {
            problems = {{"", parsed.error().message}};
        } else {
            const json::Value& draft = parsed.value();
            const json::Value* parts = draft.find("parts");
            if (parts == nullptr || !parts->is_array() || parts->as_array().empty()) {
                problems = {{"/parts", "expected a non-empty array of parts"}};
            } else {
                json::Value candidate;
                candidate["parts"] = *parts;
                if (const json::Value* parameters = draft.find("parameters");
                    parameters != nullptr && !parameters->is_null()) {
                    candidate["parameters"] = *parameters;
                } else {
                    candidate["parameters"] = json::Object{};
                }
                if (const json::Value* materials = draft.find("materials");
                    materials != nullptr && !materials->is_null()) {
                    candidate["materials"] = *materials;
                } else {
                    candidate["materials"] = json::Object{};
                }
                if (const json::Value* points = draft.find("points");
                    points != nullptr && !points->is_null()) {
                    candidate["points"] = *points;
                } else {
                    candidate["points"] = json::Array{};
                }

                json::Value check_params = candidate;
                check_params["name"] = "draft";
                check_params["export"] = json::Array{"recipe", "glb"};
                check_params["dry_run"] = true;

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
                Session scratch(session.components(), session.commands(),
                                std::move(scratch_options));
                const Reply reply = scratch.call("prop.generate", check_params);
                if (reply.ok) {
                    accepted = std::move(candidate);
                    break;
                }
                problems = problems_from_reply(reply);
            }
        }

        request.messages.push_back(std::move(response.value().message));
        request.messages.push_back(
            {.role = Role::User,
             .text = "That recipe has these problems, each at its JSON Pointer:\n" +
                     json::write(errors_json(problems), json::Style::Compact) +
                     "\nReply with the whole recipe, fixed."});
    }

    json::Value out;
    if (accepted) {
        out = std::move(*accepted);
    }
    out["attempts"] = made;
    out["model"] = model_name;
    out["usage"] = std::move(usage);
    if (replayed) {
        out["replayed"] = true;
    }
    if (!accepted) {
        Reply reply =
            Reply::failure(command::code::kInvalidParams,
                           "the model's prop recipe still has problems after " +
                               std::to_string(made) + " attempt" + (made == 1 ? "" : "s"));
        out["problems"] = errors_json(problems);
        reply.data = std::move(out);
        return reply;
    }
    return Reply::success(std::move(out));
}

}

void register_prop_draft(command::Registry& registry) {
    json::Value brief = property("string", "What the prop is like, in words.");
    brief["minLength"] = 1;
    json::Value kind = property("string", "Optional built-in or project prop kind to start from.");
    kind["minLength"] = 1;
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
    schema["required"] = json::Array{"brief"};
    schema["properties"] = json::Object{
        {"brief", std::move(brief)},
        {"role", property("string", "A role or provider from providers.json. Default: the "
                                    "\"default\" role, or the only provider.")},
        {"attempts", std::move(attempts)},
        {"kind", std::move(kind)},
        {"story", std::move(story)},
    };
    registry.add({
        .name = "prop.draft",
        .description = "Has a model from providers.json draft a .model.json prop recipe from a "
                       "brief, told the recipe schema, two built-in examples, an optional "
                       "starting kind and storyboard entries. Each draft is validated with "
                       "prop.generate in a scratch dry run and sent back with its problems.",
        .capabilities = {Capability::Read, Capability::Network},
        .effect = command::Effect::Read,
        .params = std::move(schema),
        .handler = prop_draft,
    });
}

}
