// The command palette, which runs any command the session has from a form made from its params'
// schema, and the asset library panel, which places the library's assets in the viewport.
#include "slash/editor/editor.hpp"
#include "slash/platform/file.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <utility>

namespace slash::editor {
namespace {

// Commands the palette lists at most; more words find the rest.
constexpr std::size_t kPaletteMatches = 50;
// Assets the library panel lists at most.
constexpr std::int64_t kAssetRows = 30;
// How far in front of the camera a model goes when the ground isn't under the point.
constexpr double kNoGroundDistance = 10.0;
constexpr double kMaxGroundDistance = 1000.0;
// A command's description in the palette's list is cut to this many characters.
constexpr std::size_t kListedDescription = 70;

std::string lowercase(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            if (!word.empty()) {
                words.push_back(lowercase(word));
                word.clear();
            }
        } else {
            word += c;
        }
    }
    if (!word.empty()) {
        words.push_back(lowercase(word));
    }
    return words;
}

// The first sentence of a description, cut to fit a row.
std::string brief(std::string_view description) {
    std::string out(description.substr(0, description.find(". ")));
    if (out.size() > kListedDescription) {
        out.resize(kListedDescription);
        out += "...";
    }
    return out;
}

// The type a param's schema names: its "type", or the first of a list of them that isn't null.
std::string type_of(const json::Value& schema) {
    const json::Value* type = schema.find("type");
    if (type == nullptr) {
        return {};
    }
    if (type->is_string()) {
        return type->as_string();
    }
    if (type->is_array()) {
        for (const json::Value& each : type->as_array()) {
            if (each.is_string() && each.as_string() != "null") {
                return each.as_string();
            }
        }
    }
    return {};
}

// A file name from an asset's description: its words in lower case, joined by dashes.
std::string slug(std::string_view description, std::string_view fallback) {
    constexpr std::size_t kLongest = 32;
    std::string out;
    for (const char c : description) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!out.empty() && out.back() != '-') {
            out += '-';
        }
        if (out.size() >= kLongest) {
            break;
        }
    }
    while (!out.empty() && out.back() == '-') {
        out.pop_back();
    }
    return out.empty() ? std::string(fallback) : out;
}

std::string text_of(const json::Value& value, std::string_view key) {
    const json::Value* found = value.find(key);
    return found != nullptr && found->is_string() ? found->as_string() : std::string();
}

} // namespace

// ---- The command palette ----

void Editor::open_palette(bool open) {
    palette_open_ = open;
    if (open) {
        // Opening starts at the search, whatever form was open last.
        palette_command_.clear();
        palette_fields_.clear();
        palette_result_.clear();
        palette_failed_ = false;
        palette_query_ = "\x01";
        palette_dirty_ = true;
        auto& query = world_.ecs().get<world::TextField>(world_.find("palette_query"));
        query.text.clear();
        set_palette_query({});
    }
    sync_palette();
    if (open) {
        ui::grab_focus(world_, world_.find("palette_query"));
    }
}

void Editor::set_palette_query(std::string query) {
    if (query == palette_query_) {
        return;
    }
    palette_query_ = std::move(query);
    const std::vector<std::string> words = words_of(palette_query_);
    const std::string whole = lowercase(palette_query_);
    // Names that start with the query first, then names holding it, then the rest whose name or
    // description holds every word; each in name order.
    std::vector<std::string> starts;
    std::vector<std::string> holds;
    std::vector<std::string> rest;
    for (const command::Command& command : session_->commands().commands()) {
        const std::string name = lowercase(command.name);
        const std::string text = name + " " + lowercase(command.description);
        const bool all = std::all_of(words.begin(), words.end(), [&](const std::string& word) {
            return text.find(word) != std::string::npos;
        });
        if (!all) {
            continue;
        }
        if (!whole.empty() && name.starts_with(whole)) {
            starts.push_back(command.name);
        } else if (!whole.empty() && name.find(whole) != std::string::npos) {
            holds.push_back(command.name);
        } else {
            rest.push_back(command.name);
        }
    }
    palette_matches_ = std::move(starts);
    palette_matches_.insert(palette_matches_.end(), holds.begin(), holds.end());
    palette_matches_.insert(palette_matches_.end(), rest.begin(), rest.end());
    if (palette_matches_.size() > kPaletteMatches) {
        palette_matches_.resize(kPaletteMatches);
    }
    palette_dirty_ = true;
}

Result<void> Editor::palette_pick(const std::string& command) {
    if (command.empty()) {
        palette_command_.clear();
        palette_fields_.clear();
        palette_result_.clear();
        palette_failed_ = false;
        palette_dirty_ = true;
        sync_palette();
        return {};
    }
    const command::Command* found = session_->commands().find(command);
    if (found == nullptr) {
        return make_error(ErrorCode::NotFound, "no command is named " + command);
    }
    palette_open_ = true;
    palette_command_ = command;
    palette_built_ = "\x01"; // a new form, though the same command was picked before
    palette_result_.clear();
    palette_failed_ = false;
    palette_fields_.clear();
    // Required params first, in the schema's order, then the rest by name.
    std::vector<std::string> required;
    if (const json::Value* names = found->params.find("required");
        names != nullptr && names->is_array()) {
        for (const json::Value& name : names->as_array()) {
            if (name.is_string()) {
                required.push_back(name.as_string());
            }
        }
    }
    const json::Value* properties = found->params.find("properties");
    const auto add = [&](const std::string& name, const json::Value& schema, bool needed) {
        palette_fields_.push_back(
            {.name = name,
             .type = type_of(schema),
             .required = needed,
             .control = "palette_field_" + std::to_string(palette_fields_.size())});
    };
    if (properties != nullptr && properties->is_object()) {
        for (const std::string& name : required) {
            if (const json::Value* schema = properties->find(name); schema != nullptr) {
                add(name, *schema, true);
            }
        }
        for (const auto& [name, schema] : properties->as_object()) {
            // dry_run is the session's, which every command that edits takes.
            if (name != "dry_run" &&
                std::find(required.begin(), required.end(), name) == required.end()) {
                add(name, schema, false);
            }
        }
    }
    palette_dirty_ = true;
    sync_palette();
    // An entity command's id starts as the selection.
    const bool about_entities = command.starts_with("entity.") ||
                                command.starts_with("component.") ||
                                command.starts_with("prefab.") || command.starts_with("editor.");
    for (const PaletteField& field : palette_fields_) {
        if (about_entities && field.name == "id" && field.type == "string" && !selection_.empty()) {
            set_palette_value(field.name, selection_.front());
        }
    }
    return {};
}

void Editor::set_palette_value(std::string_view param, std::string text) {
    for (const PaletteField& field : palette_fields_) {
        if (field.name == param) {
            const entt::entity control = world_.find(field.control);
            if (control != entt::null) {
                world_.ecs().get<world::TextField>(control).text = std::move(text);
            }
            return;
        }
    }
}

command::Reply Editor::palette_run() {
    if (palette_command_.empty()) {
        return command::Reply::failure(-32602, "pick a command in the palette first");
    }
    json::Value params = json::Object{};
    for (const PaletteField& field : palette_fields_) {
        const entt::entity control = world_.find(field.control);
        if (control == entt::null) {
            continue;
        }
        const std::string& text = world_.ecs().get<world::TextField>(control).text;
        if (text.empty()) {
            continue;
        }
        if (field.type == "string") {
            params[field.name] = text;
            continue;
        }
        auto parsed = json::parse(text);
        // A param of no one type, such as an enum, takes a word as a string.
        if (!parsed && field.type.empty()) {
            params[field.name] = text;
            continue;
        }
        if (!parsed) {
            palette_failed_ = true;
            palette_result_ = field.name + " isn't JSON: " + parsed.error().message;
            palette_dirty_ = true;
            return command::Reply::failure(-32602, palette_result_);
        }
        params[field.name] = std::move(parsed).value();
    }
    command::Reply reply = run(palette_command_, params);
    palette_failed_ = !reply.ok;
    palette_result_ =
        reply.ok ? json::write(reply.value, json::Style::Compact) : std::string(reply.message);
    palette_dirty_ = true;
    return reply;
}

void Editor::sync_palette() {
    auto& ecs = world_.ecs();
    ecs.get<world::Widget>(world_.find("palette_panel")).visible = palette_open_;
    ecs.get<world::Button>(world_.find("palette_toggle")).pressed = palette_open_;
    if (!palette_open_) {
        return;
    }
    const std::string& typed = ecs.get<world::TextField>(world_.find("palette_query")).text;
    if (palette_command_.empty()) {
        set_palette_query(typed);
    }
    if (!palette_dirty_) {
        return;
    }
    palette_dirty_ = false;
    const bool picked = !palette_command_.empty();
    ecs.get<world::Widget>(world_.find("palette_query")).visible = !picked;
    ecs.get<world::Widget>(world_.find("palette_scroll")).visible = !picked;
    ecs.get<world::Widget>(world_.find("palette_form")).visible = picked;

    // The list: each command and the start of its description.
    std::vector<entt::entity> rows;
    for (std::size_t i = 0; i < palette_matches_.size(); ++i) {
        const command::Command* command = session_->commands().find(palette_matches_[i]);
        json::Value row;
        row["Button"]["text"] = palette_matches_[i] + "   " +
                                (command != nullptr ? brief(command->description) : std::string());
        row["Button"]["flat"] = true;
        row["Button"]["alignment"] = "left";
        row["Button"]["clip_text"] = true;
        row["Widget"]["focus_mode"] = "none";
        row["Widget"]["sizing_horizontal"] = "expand_fill";
        rows.push_back(make("palette_match_" + std::to_string(i), row));
    }
    for (std::size_t i = palette_matches_.size();; ++i) {
        const entt::entity gone = world_.find("palette_match_" + std::to_string(i));
        if (gone == entt::null) {
            break;
        }
        world_.destroy(gone);
    }
    set_children(world_.find("palette_list"), rows);

    auto& result = ecs.get<world::Label>(world_.find("palette_result"));
    result.text = palette_result_;
    ecs.get<world::Widget>(world_.find("palette_result")).theme_colors["font_color"] =
        palette_failed_ ? Vec4{1.0F, 0.45F, 0.4F, 1.0F} : Vec4{0.75F, 0.78F, 0.84F, 1.0F};
    if (palette_built_ == palette_command_) {
        return;
    }
    palette_built_ = palette_command_;

    // The form: a row for each param, its name and a field for its value, made again for each
    // command picked.
    for (std::size_t i = 0;; ++i) {
        const std::string index = std::to_string(i);
        const entt::entity gone = world_.find("palette_row_" + index);
        if (gone == entt::null) {
            break;
        }
        world_.destroy(gone);
        world_.destroy(world_.find("palette_name_" + index));
        world_.destroy(world_.find("palette_field_" + index));
    }
    const command::Command* command =
        picked ? session_->commands().find(palette_command_) : nullptr;
    ecs.get<world::Label>(world_.find("palette_title")).text =
        command != nullptr ? command->name : std::string();
    ecs.get<world::Label>(world_.find("palette_about")).text =
        command != nullptr ? command->description : std::string();
    std::vector<entt::entity> fields;
    for (std::size_t i = 0; i < palette_fields_.size(); ++i) {
        const PaletteField& field = palette_fields_[i];
        const std::string index = std::to_string(i);
        const json::Value* schema = nullptr;
        if (command != nullptr) {
            if (const json::Value* properties = command->params.find("properties");
                properties != nullptr) {
                schema = properties->find(field.name);
            }
        }
        json::Value label;
        label["Label"]["text"] = field.name + (field.required ? " *" : "");
        label["Label"]["vertical_alignment"] = "center";
        label["Label"]["clip_text"] = true;
        label["Widget"]["min_size"] = json::Array{150.0, 0.0};
        if (schema != nullptr) {
            label["Widget"]["tooltip_text"] = text_of(*schema, "description");
        }
        const entt::entity name = make("palette_name_" + index, label);
        json::Value input;
        input["TextField"]["placeholder_text"] =
            field.type.empty() ? std::string("JSON")
                               : field.type + (field.type == "string" ? "" : " (JSON)");
        input["Widget"]["sizing_horizontal"] = "expand_fill";
        const entt::entity value = make(field.control, input);
        json::Value line;
        line["StackBox"] = json::Object{};
        line["Widget"]["theme_constants"]["separation"] = 6;
        const entt::entity row = make("palette_row_" + index, line);
        set_children(row, {name, value});
        fields.push_back(row);
    }
    set_children(world_.find("palette_fields"), fields);
}

void Editor::apply_palette_events() {
    const auto pressed = [&](std::string_view id) {
        return ui::was_pressed(world_, world_.find(id));
    };
    if (pressed("palette_toggle")) {
        open_palette(!palette_open_);
    }
    if (pressed("palette_close")) {
        open_palette(false);
    }
    if (pressed("palette_back")) {
        (void)palette_pick({});
        ui::grab_focus(world_, world_.find("palette_query"));
    }
    if (pressed("palette_run")) {
        (void)palette_run();
    }
    for (std::size_t i = 0; i < palette_matches_.size(); ++i) {
        if (pressed("palette_match_" + std::to_string(i))) {
            const std::string name = palette_matches_[i];
            (void)palette_pick(name);
            break;
        }
    }
    if (pressed("scene_tab")) {
        show_scenes(false);
        show_assets(false);
    }
    if (pressed("assets_tab")) {
        show_assets(true);
    }
    if (pressed("scenes_tab")) {
        show_scenes(true);
    }
    for (std::size_t i = 0; i < scene_files_.size(); ++i) {
        if (pressed("scene_file_" + std::to_string(i))) {
            const std::string path = scene_files_[i];
            if (auto opened = open_scene_file(path); !opened) {
                note(opened.error().message, true);
            }
            break;
        }
    }
    for (std::size_t i = 0; i < asset_rows_.size(); ++i) {
        if (pressed("asset_row_" + std::to_string(i))) {
            // A second click on the armed asset puts it down.
            arm_asset(asset_rows_[i].id == armed_asset_ ? std::string() : asset_rows_[i].id);
            break;
        }
    }
    if (pressed("asset_place") && !armed_asset_.empty()) {
        const std::string id = armed_asset_;
        arm_asset({});
        if (auto placed = place_asset(id, viewport_.size * 0.5F); !placed) {
            note(placed.error().message, true);
        }
    }
}

// ---- The asset library panel ----

void Editor::show_assets(bool shown) {
    assets_shown_ = shown;
    if (shown) {
        scenes_shown_ = false;
    }
    if (shown) {
        asset_query_ = "\x01";
    }
    assets_dirty_ = true;
    sync_assets();
}

void Editor::search_assets(std::string text) {
    asset_query_ = std::move(text);
    asset_rows_.clear();
    assets_dirty_ = true;
    if (session_->commands().find("asset.search") == nullptr) {
        assets_note_ = "This host has no asset library";
        return;
    }
    json::Value params;
    if (!asset_query_.empty()) {
        params["text"] = asset_query_;
    }
    params["limit"] = kAssetRows;
    const command::Reply found = session_->call("asset.search", params);
    if (!found.ok) {
        assets_note_ = found.message;
        return;
    }
    if (const json::Value* assets = found.value.find("assets");
        assets != nullptr && assets->is_array()) {
        for (const json::Value& asset : assets->as_array()) {
            asset_rows_.push_back({.id = text_of(asset, "id"),
                                   .type = text_of(asset, "type"),
                                   .description = text_of(asset, "description")});
        }
    }
    assets_note_ = asset_rows_.empty() ? "No assets match" : std::string();
}

void Editor::arm_asset(std::string id) {
    armed_asset_ = std::move(id);
    assets_dirty_ = true;
}

Vec2 Editor::world_point(Vec2 point) const {
    return view2d().value_or(frame_canvas_).inverse().apply(point);
}

Vec3 Editor::ground_point(Vec2 point) const {
    const std::optional<debug::Placement::Ray> ray = placement_.ray(point);
    if (!ray) {
        return {};
    }
    // Where it meets the ground, no farther than kMaxGroundDistance; looking up or along the
    // ground, the ground's point under where the ray is that far ahead.
    double along = kNoGroundDistance;
    if (static_cast<double>(ray->toward.y) < -1.0e-6) {
        along = -static_cast<double>(ray->from.y) / static_cast<double>(ray->toward.y);
        if (along < 0.0) {
            along = kNoGroundDistance; // the camera is under the ground
        }
        along = std::min(along, kMaxGroundDistance);
    }
    Vec3 at = ray->from + (ray->toward * static_cast<real_t>(along));
    at.y = 0;
    return at;
}

Result<PlacedAsset> Editor::place_asset(const std::string& id, Vec2 point) {
    if (mode_ != Mode::Edit) {
        return make_error(ErrorCode::InvalidArgument,
                          "assets are placed in Edit mode: stop the game first");
    }
    if (prompting()) {
        return make_error(ErrorCode::InvalidArgument, "a prompt is running: wait or stop it");
    }
    json::Value asked;
    asked["id"] = id;
    const command::Reply info = session_->call("asset.info", asked);
    if (!info.ok) {
        return make_error(ErrorCode::NotFound, info.message);
    }
    const std::string full = text_of(info.value, "id");
    const std::string type = text_of(info.value, "type");
    const std::string format = text_of(info.value, "format");
    PlacedAsset placed;
    placed.path = "assets/" + slug(text_of(info.value, "description"), type) + "-" +
                  full.substr(0, 6) + (format.empty() ? std::string() : "." + format);

    // The copy and the entity are one step to undo. A copy already there is used as it is, as
    // it may have been changed since.
    const std::uint64_t steps_before = session_->recorded_steps();
    // asset.use writes the disk itself, so the disk says what it did, also inside a command.
    auto on_disk = session_->resolve_path(placed.path);
    if (!on_disk) {
        return on_disk.error();
    }
    if (!platform::exists(on_disk.value())) {
        json::Value use;
        use["id"] = full;
        use["path"] = placed.path;
        if (const command::Reply used = run("asset.use", use); !used.ok) {
            return make_error(ErrorCode::InvalidArgument, used.message);
        }
        // asset.use leaves no undo step: the copy gets one of its own, joined to the entity's.
        if (auto after = platform::read_file(on_disk.value()); after) {
            session_->record_file_step("place " + placed.path, placed.path, std::nullopt,
                                       std::move(after).value());
        }
    }
    json::Value made;
    if (type == "image") {
        const Vec2 at = world_point(point);
        made["components"]["Transform2D"]["position"] =
            json::Array{static_cast<double>(at.x), static_cast<double>(at.y)};
        made["components"]["Sprite2D"]["texture"] = placed.path;
    } else if (type == "model") {
        const Vec3 at = ground_point(point);
        made["components"]["Transform3D"]["position"] = json::Array{
            static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z)};
        made["components"]["Model3D"]["mesh"] = placed.path;
    }
    if (made.is_object()) {
        const command::Reply created = run("entity.create", made);
        if (!created.ok) {
            // The copy stays, as its own undo step.
            return make_error(ErrorCode::InvalidArgument, created.message);
        }
        placed.entity = text_of(created.value, "id");
    }
    const std::uint64_t steps = session_->recorded_steps() - steps_before;
    if (steps > 1) {
        session_->merge_undo(static_cast<std::size_t>(steps), "place " + placed.path);
    }
    if (!placed.entity.empty()) {
        (void)select({placed.entity});
    }
    return placed;
}

void Editor::sync_assets() {
    auto& ecs = world_.ecs();
    const bool entities = !assets_shown_ && !scenes_shown_;
    for (const auto& [tab, shown] :
         {std::pair{"scene_tab", entities}, std::pair{"assets_tab", assets_shown_},
          std::pair{"scenes_tab", scenes_shown_}}) {
        auto& button = ecs.get<world::Button>(world_.find(tab));
        button.pressed = shown;
        button.flat = !shown;
    }
    for (const char* id : {"scene_add", "scene_scroll"}) {
        ecs.get<world::Widget>(world_.find(id)).visible = entities;
    }
    sync_scenes();
    for (const char* id : {"asset_query", "assets_scroll", "asset_bar"}) {
        ecs.get<world::Widget>(world_.find(id)).visible = assets_shown_;
    }
    if (!assets_shown_) {
        return;
    }
    const std::string& typed = ecs.get<world::TextField>(world_.find("asset_query")).text;
    if (typed != asset_query_) {
        search_assets(typed);
    }
    if (!assets_dirty_) {
        return;
    }
    assets_dirty_ = false;
    std::vector<entt::entity> rows;
    for (std::size_t i = 0; i < asset_rows_.size(); ++i) {
        const AssetRow& asset = asset_rows_[i];
        json::Value row;
        row["Button"]["text"] = asset.type + " · " + asset.description;
        row["Button"]["toggles"] = true;
        row["Button"]["alignment"] = "left";
        row["Button"]["clip_text"] = true;
        row["Widget"]["focus_mode"] = "none";
        row["Widget"]["sizing_horizontal"] = "expand_fill";
        row["Widget"]["tooltip_text"] = asset.id;
        const entt::entity made = make("asset_row_" + std::to_string(i), row);
        auto& button = ecs.get<world::Button>(made);
        button.pressed = asset.id == armed_asset_;
        button.flat = !button.pressed;
        rows.push_back(made);
    }
    for (std::size_t i = asset_rows_.size();; ++i) {
        const entt::entity gone = world_.find("asset_row_" + std::to_string(i));
        if (gone == entt::null) {
            break;
        }
        world_.destroy(gone);
    }
    set_children(world_.find("asset_list"), rows);
    ecs.get<world::Button>(world_.find("asset_place")).disabled = armed_asset_.empty();
    std::string note = assets_note_;
    if (!armed_asset_.empty()) {
        note = "Click in the viewport to place it";
    }
    ecs.get<world::Label>(world_.find("assets_note")).text = std::move(note);
}

} // namespace slash::editor
