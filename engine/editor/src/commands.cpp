#include "slash/editor/editor.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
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

json::Value number(std::string_view description) {
    json::Value out;
    out["type"] = "number";
    out["description"] = description;
    return out;
}

json::Value numbers(std::size_t count, std::string_view description) {
    json::Value out;
    out["type"] = "array";
    out["items"]["type"] = "number";
    out["minItems"] = static_cast<std::int64_t>(count);
    out["maxItems"] = static_cast<std::int64_t>(count);
    out["description"] = description;
    return out;
}

json::Value camera_json(const EditorCamera& camera) {
    json::Value out;
    out["active"] = camera.active;
    out["center"] = json::Array{to_float(camera.center.x), to_float(camera.center.y)};
    out["zoom"] = camera.zoom;
    out["target"] = json::Array{to_float(camera.target.x), to_float(camera.target.y),
                                to_float(camera.target.z)};
    out["yaw"] = camera.yaw;
    out["pitch"] = camera.pitch;
    out["distance"] = camera.distance;
    return out;
}

real_t component(const json::Value& array, std::size_t index) {
    return static_cast<real_t>(array.as_array()[index].as_double());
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

    json::Value tool;
    tool["type"] = "object";
    tool["additionalProperties"] = false;
    tool["required"] = json::Array{"tool"};
    tool["properties"]["tool"]["enum"] = json::Array{"select", "move", "rotate", "scale"};
    tool["properties"]["tool"]["description"] =
        "What a press in the viewport does: select, or move, rotate or scale the selection by "
        "the handles drawn on it.";
    registry.add({
        .name = "editor.tool",
        .description = "Picks the viewport's tool in the person's editor, as its toolbar and the "
                       "Q, W, E and R keys do. Returns editor.state.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = std::move(tool),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                editor.set_tool(*tool_from_name(params.find("tool")->as_string()));
                return state_reply(editor);
            },
    });

    json::Value pick;
    pick["type"] = "object";
    pick["additionalProperties"] = false;
    pick["required"] = json::Array{"at"};
    pick["properties"]["at"] = numbers(2, "A point of the viewport, in its pixels from the top "
                                          "left, as editor.state's viewport sizes it.");
    pick["properties"]["select"]["type"] = "boolean";
    pick["properties"]["select"]["description"] =
        "Also select what is there, as clicking it does; nothing there selects nothing.";
    registry.add({
        .name = "editor.pick",
        .description =
            "The entity the person's editor shows at a point of its viewport, as clicking there "
            "would select it: the 2D item drawn last that covers it, else the nearest 3D shape, "
            "else an origin within 6 pixels. Returns {id}, null for nothing. Needs the editor's "
            "window: it fails in Headless Mode, where no frame is drawn.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = std::move(pick),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                const json::Value& at = *params.find("at");
                auto picked = editor.pick({component(at, 0), component(at, 1)});
                if (!picked) {
                    return command::Reply::failure(-32002, picked.error().message);
                }
                const json::Value* selecting = params.find("select");
                if (selecting != nullptr && selecting->as_bool()) {
                    std::vector<std::string> ids;
                    if (!picked.value().empty()) {
                        ids.push_back(picked.value());
                    }
                    (void)editor.select(std::move(ids));
                }
                json::Value out;
                out["id"] = picked.value().empty() ? json::Value() : json::Value(picked.value());
                return command::Reply::success(std::move(out));
            },
    });

    json::Value camera;
    camera["type"] = "object";
    camera["additionalProperties"] = false;
    camera["properties"]["center"] = numbers(2, "The 2D world's point at the viewport's middle.");
    camera["properties"]["zoom"] = number("Viewport pixels per 2D world pixel, 0.01 to 100.");
    camera["properties"]["target"] = numbers(3, "The 3D point the view orbits and looks at.");
    camera["properties"]["yaw"] = number("Radians round y; 0 looks along -z.");
    camera["properties"]["pitch"] = number("Radians above level, looking down when positive.");
    camera["properties"]["distance"] = number("Meters from the target.");
    camera["properties"]["focus"]["type"] = "string";
    camera["properties"]["focus"]["description"] =
        "An entity's ID: centers the view on it, as the F key does.";
    camera["properties"]["reset"]["type"] = "boolean";
    camera["properties"]["reset"]["description"] =
        "Goes back to the game's own cameras, as the Game view button does.";
    registry.add({
        .name = "editor.camera",
        .description =
            "Reads or moves the camera the person's editor shows the world through in Edit mode: "
            "the 2D view's center and zoom and the 3D view's orbit. Setting any of them, or "
            "focus, makes it active in place of the game's cameras until reset. With no params, "
            "reads it. Returns the camera, with active.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = std::move(camera),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                const json::Value* reset = params.find("reset");
                if (reset != nullptr && reset->as_bool()) {
                    editor.reset_camera();
                }
                if (const json::Value* focus = params.find("focus"); focus != nullptr) {
                    if (auto focused = editor.focus(focus->as_string()); !focused) {
                        json::Value data;
                        data["path"] = "/focus";
                        return command::Reply::failure(-32001, focused.error().message,
                                                       std::move(data));
                    }
                }
                bool moved = false;
                // Fields not given stay where the view is now, the game's view included.
                for (const char* field : {"center", "target", "zoom", "yaw", "pitch", "distance"}) {
                    if (params.find(field) != nullptr) {
                        editor.wake_camera();
                        break;
                    }
                }
                EditorCamera to = editor.camera();
                if (const json::Value* value = params.find("center"); value != nullptr) {
                    to.center = {component(*value, 0), component(*value, 1)};
                    moved = true;
                }
                if (const json::Value* value = params.find("target"); value != nullptr) {
                    to.target = {component(*value, 0), component(*value, 1), component(*value, 2)};
                    moved = true;
                }
                const auto read = [&](std::string_view name, float& field) {
                    if (const json::Value* value = params.find(name); value != nullptr) {
                        field = static_cast<float>(value->as_double());
                        moved = true;
                    }
                };
                read("zoom", to.zoom);
                read("yaw", to.yaw);
                read("pitch", to.pitch);
                read("distance", to.distance);
                if (moved) {
                    editor.set_camera(to);
                }
                return command::Reply::success(camera_json(editor.camera()));
            },
    });

    json::Value prompt;
    prompt["type"] = "object";
    prompt["additionalProperties"] = false;
    prompt["required"] = json::Array{"text"};
    prompt["properties"]["text"]["type"] = "string";
    prompt["properties"]["text"]["description"] =
        "What to change, as the person would type it in the prompt panel; @path.png sends that "
        "project image too.";
    prompt["properties"]["images"]["type"] = "array";
    prompt["properties"]["images"]["items"]["type"] = "string";
    prompt["properties"]["images"]["description"] =
        "Project images (.png, .jpg, .gif or .webp) to send with it.";
    prompt["properties"]["view"]["type"] = "boolean";
    prompt["properties"]["view"]["description"] =
        "Also send a picture of the viewport as the next frame draws it.";
    registry.add({
        .name = "editor.prompt",
        .description =
            "Sends a prompt from the person's editor's prompt panel to the model providers.json's "
            "assistant role names, which edits the world with the engine's commands until it "
            "replies; its changes are then one undo step. It runs in the background: "
            "editor.state's prompt says when it is done and its last line. Fails while one runs, "
            "while the game plays, and with no model. Returns editor.state.",
        .capabilities = {command::Capability::Read, command::Capability::Edit,
                         command::Capability::Filesystem, command::Capability::Network},
        .effect = command::Effect::Read,
        .params = std::move(prompt),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                PromptOptions options;
                if (const json::Value* images = params.find("images"); images != nullptr) {
                    for (const json::Value& image : images->as_array()) {
                        options.images.push_back(image.as_string());
                    }
                }
                if (const json::Value* view = params.find("view"); view != nullptr) {
                    options.view = view->as_bool();
                }
                if (auto sent = editor.prompt(params.find("text")->as_string(), options); !sent) {
                    const std::string& message = sent.error().message;
                    if (message.starts_with("/images/")) {
                        json::Value data;
                        data["path"] = message.substr(0, message.find(':'));
                        return command::Reply::failure(-32001, message, std::move(data));
                    }
                    return command::Reply::failure(-32002, message);
                }
                return state_reply(editor);
            },
    });

    json::Value code;
    code["type"] = "object";
    code["additionalProperties"] = false;
    code["properties"]["path"]["type"] = "string";
    code["properties"]["path"]["description"] =
        "A C++ file to open in the code panel, as code.list names it.";
    code["properties"]["discard"]["type"] = "boolean";
    code["properties"]["discard"]["description"] =
        "Open the path even though the open file has unsaved changes, dropping them.";
    code["properties"]["shown"]["type"] = "boolean";
    code["properties"]["shown"]["description"] =
        "Show the code panel in the viewport's place, or the game again; true with a path.";
    registry.add({
        .name = "editor.code",
        .description = "Opens a C++ file in the person's editor's code panel, or shows or hides "
                       "the panel, as its Code button and file list do. Returns editor.state, "
                       "whose code says the file, whether it has unsaved changes and how many "
                       "errors and warnings the last check found.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = std::move(code),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                if (const json::Value* path = params.find("path"); path != nullptr) {
                    const json::Value* discard = params.find("discard");
                    if (auto opened = editor.open_code(path->as_string(),
                                                       discard != nullptr && discard->as_bool());
                        !opened) {
                        json::Value data;
                        data["path"] = "/path";
                        return command::Reply::failure(-32001, opened.error().message,
                                                       std::move(data));
                    }
                }
                if (const json::Value* shown = params.find("shown"); shown != nullptr) {
                    editor.show_code(shown->as_bool());
                }
                return state_reply(editor);
            },
    });

    json::Value place;
    place["type"] = "object";
    place["additionalProperties"] = false;
    place["required"] = json::Array{"id"};
    place["properties"]["id"]["type"] = "string";
    place["properties"]["id"]["description"] =
        "The library asset, or the start of its ID, as asset.search finds it.";
    place["properties"]["at"] =
        numbers(2, "Where in the viewport, in its pixels from its top left; its middle when left "
                   "out.");
    registry.add({
        .name = "editor.place",
        .description =
            "Places a library asset in the person's editor as its asset library panel does: "
            "copies it into the project's assets folder (asset.use) and, for an image, makes an "
            "entity with a Sprite2D of it on the 2D world at that point of the viewport; for a "
            "model, one with a Model3D of it on the ground (y = 0) under the point. The copy and "
            "the entity are one undo step, and the entity is selected. Returns the asset's "
            "path, the entity's ID (none for a sound or music) and editor.state.",
        .capabilities = {command::Capability::Read, command::Capability::Edit,
                         command::Capability::Filesystem},
        .effect = command::Effect::Compound,
        .params = std::move(place),
        .handler =
            [&editor](command::Session& /*session*/, const json::Value& params) {
                Vec2 at = editor.viewport().size * 0.5F;
                if (const json::Value* point = params.find("at"); point != nullptr) {
                    at = {component(*point, 0), component(*point, 1)};
                }
                auto placed = editor.place_asset(params.find("id")->as_string(), at);
                if (!placed) {
                    return command::Reply::failure(-32002, placed.error().message);
                }
                json::Value out;
                out["path"] = placed.value().path;
                if (!placed.value().entity.empty()) {
                    out["entity"] = placed.value().entity;
                }
                out["editor"] = editor.state();
                return command::Reply::success(std::move(out));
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
