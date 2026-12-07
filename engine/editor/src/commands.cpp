#include "slash/editor/editor.hpp"

#include <string>
#include <utility>
#include <vector>

namespace slash::editor {
namespace {

json::Value no_params() {
    json::Value params;
    params["type"] = "object";
    params["additionalProperties"] = false;
    params["properties"] = json::Object{};
    return params;
}

command::Reply state_reply(const Editor& editor) {
    return command::Reply::success(editor.state());
}

} // namespace

void register_commands(command::Registry& registry, Editor& editor) {
    registry.add({
        .name = "editor.state",
        .description =
            "What the person's editor shows: edit or play mode, whether the game plays, the "
            "selected entities, the viewport's rect in the window, how many entities the scene "
            "panel lists, the inspector's fields (each as its text) and the console's last line.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = no_params(),
        .handler = [&editor](command::Session& /*session*/,
                             const json::Value& /*params*/) { return state_reply(editor); },
    });

    json::Value select;
    select["type"] = "object";
    select["additionalProperties"] = false;
    select["required"] = json::Array{"ids"};
    select["properties"]["ids"]["type"] = "array";
    select["properties"]["ids"]["items"]["type"] = "string";
    select["properties"]["ids"]["description"] =
        "The entities to select, the first being the one the inspector shows; [] selects none.";
    registry.add({
        .name = "editor.select",
        .description = "Selects entities in the person's editor, as clicking them in the scene "
                       "panel does, so the inspector shows the first. Returns editor.state.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = std::move(select),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                std::vector<std::string> ids;
                for (const json::Value& id : params.find("ids")->as_array()) {
                    ids.push_back(id.as_string());
                }
                if (auto selected = editor.select(std::move(ids)); !selected) {
                    const std::string& message = selected.error().message;
                    json::Value data;
                    data["path"] = message.substr(0, message.find(':'));
                    return command::Reply::failure(-32001, message, std::move(data));
                }
                return state_reply(editor);
            },
    });

    registry.add({
        .name = "editor.play",
        .description = "Plays the game in the person's editor from the world as it is, as the "
                       "Play button does: editor.stop goes back to it. Returns editor.state.",
        .capabilities = {command::Capability::Run},
        .effect = command::Effect::Read,
        .params = no_params(),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& /*params*/) {
                if (auto played = editor.play(); !played) {
                    return command::Reply::failure(-32002, played.error().message);
                }
                return state_reply(editor);
            },
    });

    registry.add({
        .name = "editor.stop",
        .description = "Stops the game playing in the person's editor and puts the world back as "
                       "it was when it started playing, as the Stop button does. Returns "
                       "editor.state.",
        .capabilities = {command::Capability::Run, command::Capability::Edit},
        .effect = command::Effect::Compound,
        .params = no_params(),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& /*params*/) {
                if (auto stopped = editor.stop(); !stopped) {
                    return command::Reply::failure(-32002, stopped.error().message);
                }
                return state_reply(editor);
            },
    });
}

} // namespace slash::editor
