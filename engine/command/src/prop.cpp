#include "slash/command/prop.hpp"
#include "slash/core/log.hpp"


#include "character_look.hpp"
#include "model_export.hpp"
#include "paint_bake.hpp"
#include "params.hpp"
#include "stage.hpp"
#include "staging.hpp"
#include "values.hpp"

#include "slash/command/model_cleanup.hpp"
#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/prop.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/storyboard/storyboard.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// prop.generate: a prop's model recipe, and a .standard_material.json file for each of its
// materials, made from a kind of prop, from parts, or from a recipe it made before; its variants
// (forms of the recipe), its .glb file (painted, with textures baked from a weathering stack, when
// the brief reads a condition word) and its 3D prefab. Built with -ffp-contract=off, so the
// collision box and the palette colors are the same everywhere.
namespace slash::command {

void timing_tick(const char* step, const std::string& what = "");

using namespace character;
namespace {

constexpr std::string_view kRecipeSuffix = ".model.json";
constexpr std::string_view kMaterialSuffix = ".standard_material.json";
constexpr std::string_view kKindFolder = "props/kinds/";
constexpr std::string_view kDefaultOut = "props";
constexpr std::string_view kCollisionPart = "collision-convcolonly";
constexpr std::string_view kGlbSuffix = ".glb";
constexpr std::string_view kPaintSuffix = ".paint.json";
constexpr std::string_view kPrefabSuffix = ".prefab.json";
// What a kind's ranges make of a saved parameter: a quarter either way.
constexpr double kRangeShare = 0.25;

enum class Source : std::uint8_t { Kind, Parts, Recipe };

// What the collision hints of model.hpp end a node's name with.
bool is_collision_name(std::string_view name) {
    std::string lower(name);
    std::ranges::transform(lower, lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const std::string_view hint : {"col", "colonly", "convcol", "convcolonly"}) {
        for (const char separator : {'-', '_'}) {
            const std::string ending = std::string(1, separator) + std::string(hint);
            if (lower.ends_with(ending)) {
                return true;
            }
        }
    }
    return false;
}

// A folder without its trailing slashes; "" for the project's root.
std::string folder_of(std::string folder) {
    while (folder.ends_with('/')) {
        folder.pop_back();
    }
    return folder == "." ? std::string() : folder;
}

bool has_letter_or_digit(std::string_view name) {
    return std::ranges::any_of(
        name, [](unsigned char c) { return (c < 0x80U) && (std::isalnum(c) != 0); });
}

// A name that can be part of a file's name.
bool is_file_word(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, [](unsigned char c) {
        return (c < 0x80U) && (std::isalnum(c) != 0 || c == '_' || c == '-');
    });
}

// A number as JSON, a whole one as an integer.
json::Value number_value(double value) {
    const double out = rounded(value);
    if (out == std::floor(out) && std::abs(out) < 1.0e12) {
        return static_cast<std::int64_t>(out);
    }
    return out;
}

json::Value vector_of(Vec3 v) {
    return json::Array{number_value(v.x), number_value(v.y), number_value(v.z)};
}

// A written file as the reply's `files` lists it: its path, its size in bytes and the start of
// its SHA-256.
json::Value file_entry(const std::string& path, const std::string& bytes) {
    json::Value entry;
    entry["path"] = path;
    entry["bytes"] = static_cast<std::int64_t>(bytes.size());
    entry["hash"] = sha256_hex(bytes).substr(0, 12);
    return entry;
}

json::Value text_list(const std::vector<std::string>& words) {
    json::Array out;
    for (const std::string& word : words) {
        out.emplace_back(word);
    }
    return out;
}

// ---- the storyboard: palettes and the triangle budget ----

// Whether a link names the path, or a folder the path is in (as storyboard's style_links.hpp
// covers, which is private to that module).
bool link_covers(std::string_view link, std::string_view path) {
    return path.starts_with(link) && (path.size() == link.size() || path[link.size()] == '/');
}

struct Board {
    // The colors of the palette entries covering the recipe's path, in sRGB from 0 to 1.
    std::vector<Vec4> palette;
    std::optional<storyboard::BudgetLimit> budget;
};

// What the storyboard says of the recipe at `path`. A storyboard that fails to load says nothing.
Board board_for(Session& session, std::string_view path) {
    Board board;
    auto loaded = storyboard::load(
        [&session](std::string_view file) { return session.read_project_file(file); });
    if (!loaded) {
        return board;
    }
    const json::Object& entries = loaded.value().entries;
    for (const auto& [id, entry] : entries) {
        if (!std::string_view(id).starts_with("palette/")) {
            continue;
        }
        const json::Value* links = entry.find("links");
        if (links == nullptr || !links->is_array() ||
            std::ranges::none_of(links->as_array(), [&](const json::Value& link) {
                return link.is_string() && link_covers(link.as_string(), path);
            })) {
            continue;
        }
        const json::Value* colors = entry.find("colors");
        if (colors == nullptr || !colors->is_object()) {
            continue;
        }
        for (const auto& [name, color] : colors->as_object()) {
            if (const auto rgb = hex_color(color)) {
                board.palette.push_back({static_cast<float>((*rgb)[0]) / 255.0F,
                                         static_cast<float>((*rgb)[1]) / 255.0F,
                                         static_cast<float>((*rgb)[2]) / 255.0F, 1.0F});
            }
        }
    }
    board.budget = storyboard::budget_for(entries, path, "triangles");
    return board;
}

// ---- kinds ----

// The kind a file of props/kinds/ is, if it is one.
void add_kind_named(std::vector<std::string>& out, std::string_view path) {
    if (path.starts_with(kKindFolder) && path.ends_with(kRecipeSuffix) &&
        path.size() > kKindFolder.size() + kRecipeSuffix.size()) {
        const std::string name(path.substr(kKindFolder.size(), path.size() - kKindFolder.size() -
                                                                   kRecipeSuffix.size()));
        if (is_file_word(name) && std::ranges::find(out, name) == out.end()) {
            out.push_back(name);
        }
    }
}

// The project's kinds, by name: the files of props/kinds/ and those an earlier command of the
// batch staged there.
std::vector<std::string> project_kinds(Session& session) {
    std::vector<std::string> out;
    const std::string folder = session.options().project_root + "/" +
                               std::string(kKindFolder.substr(0, kKindFolder.size() - 1));
    if (auto listed = platform::list_folder(folder); listed) {
        for (const platform::FolderListing::File& file : listed.value().files) {
            add_kind_named(out, std::string(kKindFolder) + file.name);
        }
    }
    for (const auto& entry : session.staged_texts()) {
        add_kind_named(out, entry.first);
    }
    return out;
}

// A kind: the project's file props/kinds/<name>.model.json, read through the session so a file
// an earlier command of the batch staged is found, else a built-in kind. A missing kind or one
// that doesn't parse is the message of the error, which a caller points where it likes.
Result<scene3d::PropKind> find_kind(Session& session, const std::string& name) {
    if (is_file_word(name)) {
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
            return kind;
        }
        for (const scene3d::PropKind& builtin : scene3d::builtin_prop_kinds()) {
            if (builtin.name == name) {
                return builtin;
            }
        }
    }
    std::vector<std::string> names = project_kinds(session);
    for (const scene3d::PropKind& builtin : scene3d::builtin_prop_kinds()) {
        names.push_back(builtin.name);
    }
    std::string message = "no prop kind " + quoted(name);
    if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    } else {
        std::ranges::sort(names);
        std::string list;
        for (const std::string& each : names) {
            list += (list.empty() ? "" : ", ") + each;
        }
        message += "; the kinds are " + list;
    }
    return make_error(ErrorCode::NotFound, std::move(message));
}

// The kind a recipe made of parts, or read back from a file that names none, stands for: every
// material a slot of the plain word "painted", the first by name primary, no words and no
// ranges, so a brief's material, color and condition words still read.
scene3d::PropKind stand_in_kind(const std::string& name, const std::vector<std::string>& slots) {
    json::Value prop;
    prop["group"] = "project";
    json::Value slot_words = json::Object{};
    for (const std::string& slot : slots) {
        slot_words[slot] = "painted";
    }
    prop["slots"] = std::move(slot_words);
    if (!slots.empty()) {
        prop["primary"] = slots.front();
    }
    json::Value recipe;
    recipe["prop"] = std::move(prop);
    return {name, "project", std::move(recipe)};
}

std::vector<std::string> keys_of(const json::Value* object) {
    std::vector<std::string> out;
    if (object != nullptr && object->is_object()) {
        for (const auto& entry : object->as_object()) {
            out.push_back(entry.first);
        }
    }
    return out;
}

// ---- where problems point ----

// Where a problem of the recipe a command built is pointed: the params that made it.
struct Pointer {
    Source source = Source::Kind;
    // The parts the params gave; any problem further along is in what the command added.
    std::size_t given_parts = 0;
    // The variants' names, in the order the params gave them: a problem in a form is at its index.
    std::vector<std::string> variants{}; // NOLINT(readability-redundant-member-init)

    [[nodiscard]] Reply operator()(std::string_view at, const std::string& message) const {
        const std::string prefixed =
            (at.empty() ? std::string() : std::string(at) + ": ") + message;
        // A form the params made is at its index; with recipe there are no variants params, and
        // the forms are the recipe's own to edit, so a problem in one is at /recipe.
        constexpr std::string_view kForms = "/variants/";
        if (source != Source::Recipe && at.starts_with(kForms)) {
            const std::string_view rest = at.substr(kForms.size());
            const std::string_view name = rest.substr(0, rest.find('/'));
            const auto found = std::ranges::find(variants, name);
            if (found != variants.end()) {
                return param_error(code::kInvalidParams,
                                   std::string(kForms) +
                                       std::to_string(std::distance(variants.begin(), found)),
                                   prefixed);
            }
        }
        if (source == Source::Kind) {
            return param_error(code::kInvalidParams, "/kind", prefixed);
        }
        if (source == Source::Recipe) {
            return param_error(code::kInvalidParams, "/recipe", prefixed);
        }
        // The params name these as the recipe does, so a pointer into them is the right one.
        for (const std::string_view own : {"/parts", "/parameters", "/materials", "/points"}) {
            if (at == own ||
                (at.starts_with(own) && at.size() > own.size() && at[own.size()] == '/')) {
                if (own == "/parts" && at.size() > own.size()) {
                    // The index the recipe's pointer names, if it is one.
                    const std::string_view index = at.substr(own.size() + 1);
                    std::size_t number = 0;
                    const auto [end, error] =
                        std::from_chars(index.data(), index.data() + index.size(), number);
                    if (error == std::errc() && end != index.data() && number >= given_parts) {
                        break;
                    }
                }
                // recipe.cpp's own wording of the shape limit, which is the command's to point at
                // /parts (a test pins it).
                if (message.starts_with("makes more than ")) {
                    break;
                }
                return param_error(code::kInvalidParams, std::string(at), message);
            }
        }
        return param_error(code::kInvalidParams, "/parts", prefixed);
    }
};

// ---- building a recipe ----

// A recipe built and measured.
struct Built {
    scene3d::ModelSummary summary;
};

// Checks the recipe at `path` as a model file, then builds it. A problem is the failed reply.
std::optional<Built> build_recipe(const json::Value& doc, const std::string& path,
                                  const scene3d::ModelReader& read, const Pointer& pointer,
                                  Reply& failed) {
    const std::string text = json::write(doc);
    if (const auto problems = scene3d::check_model(text, path, read); !problems.empty()) {
        failed = pointer(problems.front().path, problems.front().message);
        return std::nullopt;
    }
    auto model = scene3d::load_model(text, path, read);
    if (!model) {
        failed = pointer("", model.error().message);
        return std::nullopt;
    }
    return Built{scene3d::summarize(model.value())};
}

// The first top-level part that builds to nothing on its own, if any: the one that subtracts too
// much, when the whole model is empty.
std::optional<std::size_t> emptied_part(const json::Value& doc, const std::string& path,
                                        const scene3d::ModelReader& read) {
    const json::Value* parts = doc.find("parts");
    if (parts == nullptr || !parts->is_array()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < parts->as_array().size(); ++i) {
        json::Value alone = doc;
        alone.as_object().erase("points");
        alone["parts"] = json::Array{parts->as_array()[i]};
        auto model = scene3d::load_model(json::write(alone), path, read);
        if (model && scene3d::summarize(model.value()).triangles == 0) {
            return i;
        }
    }
    return std::nullopt;
}

// Whether every top-level part only collides, so the recipe draws nothing.
bool only_collides(const json::Value& doc) {
    const json::Value* parts = doc.find("parts");
    if (parts == nullptr || !parts->is_array() || parts->as_array().empty()) {
        return false;
    }
    return std::ranges::all_of(parts->as_array(), [](const json::Value& part) {
        const json::Value* name = part.find("name");
        return name != nullptr && name->is_string() && is_collision_name(name->as_string());
    });
}

bool has_collision(const json::Value& doc) {
    const json::Value* parts = doc.find("parts");
    if (parts == nullptr || !parts->is_array()) {
        return false;
    }
    return std::ranges::any_of(parts->as_array(), [](const json::Value& part) {
        const json::Value* name = part.find("name");
        return name != nullptr && name->is_string() && is_collision_name(name->as_string());
    });
}

// A box fit to the model's bounds, as a part that collides only.
json::Value collision_part(const scene3d::Bounds& bounds) {
    constexpr auto kThinnest = static_cast<real_t>(0.001);
    const Vec3 size{std::max(bounds.max.x - bounds.min.x, kThinnest),
                    std::max(bounds.max.y - bounds.min.y, kThinnest),
                    std::max(bounds.max.z - bounds.min.z, kThinnest)};
    const Vec3 centre{(bounds.min.x + bounds.max.x) / 2, (bounds.min.y + bounds.max.y) / 2,
                      (bounds.min.z + bounds.max.z) / 2};
    json::Value part;
    part["name"] = std::string(kCollisionPart);
    part["shape"] = "box";
    part["size"] = vector_of(size);
    part["position"] = vector_of(centre);
    return part;
}

// ---- materials ----

// What the materials of a recipe come to: the files to write (by slot, each with its path and
// bytes), what each slot's material is as the recipe names it (a path, or the material as
// given), the material itself and the word it was made of.
struct Materials {
    struct File {
        std::string path;
        std::string bytes;
    };
    std::map<std::string, File> files;
    std::map<std::string, json::Value> refs;
    std::map<std::string, std::string> words;
};

std::string material_path(const std::string& prefix, const std::string& slot) {
    return prefix + slot + std::string(kMaterialSuffix);
}

// Writes the file of a slot made of a material word.
void make_slot(Materials& out, const std::string& prefix, const std::string& slot,
               const std::string& word, std::span<const Vec4> palette, std::uint64_t seed) {
    const std::string path = material_path(prefix, slot);
    out.files[slot] = {path, json::write(scene3d::prop_material(word, palette, seed))};
    out.refs[slot] = path;
    out.words[slot] = word;
}

// Writes a material given inline as a file of its own, with no word recorded for it.
void inline_slot(Materials& out, const std::string& prefix, const std::string& slot,
                 const json::Value& given) {
    json::Value file = given;
    file["format"] = 1;
    const std::string path = material_path(prefix, slot);
    out.files[slot] = {path, json::write(file)};
    out.refs[slot] = path;
}

// The word a slot is made of: the brief's, else the kind's (a null or empty slot has none).
std::optional<std::string> word_for(const scene3d::PropWish& wish, const json::Value* kind_slots,
                                    const std::string& slot) {
    if (const auto given = wish.slot_materials.find(slot); given != wish.slot_materials.end()) {
        return given->second;
    }
    if (kind_slots != nullptr) {
        if (const json::Value* word = kind_slots->find(slot);
            word != nullptr && word->is_string() && !word->as_string().empty()) {
            return word->as_string();
        }
    }
    return std::nullopt;
}

const json::Value* slots_of(const scene3d::PropKind& kind) {
    const json::Value* prop = kind.recipe.find("prop");
    return prop != nullptr ? prop->find("slots") : nullptr;
}

// ---- the command ----

struct Plan {
    Source source = Source::Kind;
    std::string stem;
    std::string folder;
    std::string prefix; // the folder and a slash, or ""
    std::string recipe_path;
    std::string brief;
    std::uint64_t seed = 0;
    Board board;
};

// What a source makes: the recipe as it will be written, its materials and what the brief said.
struct Made {
    json::Value doc;
    Materials materials;
    scene3d::PropWish wish;
    // The kind it came from, if any; its name is the reply's.
    std::optional<scene3d::PropKind> kind;
};

// A recipe made of a kind and a brief.
std::optional<Made> make_from_kind(Session& session, const Plan& plan, const json::Value& params,
                                   Reply& failed) {
    auto kind = find_kind(session, params.find("kind")->as_string());
    if (!kind) {
        failed = param_error(kind.error(), "/kind");
        return std::nullopt;
    }
    Made made;
    made.wish = scene3d::read_prop_brief(plan.brief, kind.value());
    auto doc = scene3d::make_prop_recipe(kind.value(), made.wish, plan.seed);
    if (!doc) {
        failed = param_error(doc.error(), "/kind");
        return std::nullopt;
    }
    made.doc = std::move(doc).value();
    if (!plan.brief.empty()) {
        made.doc["prop"]["brief"] = plan.brief;
    }
    const json::Value* slots = slots_of(kind.value());
    const std::string prefix = plan.prefix + plan.stem + "_";
    // A material no slot names stays in the recipe as the kind wrote it; an inline one is written
    // as a file of its own, with no word so later saves keep it too.
    for (const std::string& slot : keys_of(made.doc.find("materials"))) {
        if (const auto word = word_for(made.wish, slots, slot)) {
            make_slot(made.materials, prefix, slot, *word, plan.board.palette, plan.seed);
            made.doc["materials"][slot] = made.materials.refs[slot];
        } else if (const json::Value* given = made.doc["materials"].find(slot);
                   given != nullptr && given->is_object() && given->find("extends") == nullptr) {
            inline_slot(made.materials, prefix, slot, *given);
            made.doc["materials"][slot] = made.materials.refs[slot];
        }
    }
    made.kind = std::move(kind).value();
    return made;
}

// A recipe made of parts, the materials as given except where the brief names them.
std::optional<Made> make_from_parts(const Plan& plan, const json::Value& params, Reply& failed) {
    Made made;
    made.doc["format"] = 1;
    for (const std::string_view field : {"parameters", "materials", "points"}) {
        if (const json::Value* given = params.find(field); given != nullptr) {
            made.doc[std::string(field)] = *given;
        }
    }
    made.doc["parts"] = *params.find("parts");
    const std::vector<std::string> slots = keys_of(made.doc.find("materials"));
    for (const std::string& slot : slots) {
        if (!is_file_word(slot)) {
            failed = param_error(code::kInvalidParams, "/materials/" + json::pointer_escape(slot),
                                 "a material's name is part of a file's name: use letters, digits, "
                                 "'-' and '_'");
            return std::nullopt;
        }
    }
    const scene3d::PropKind stand_in = stand_in_kind(plan.stem, slots);
    made.wish = scene3d::read_prop_brief(plan.brief, stand_in);
    if (!plan.brief.empty()) {
        made.doc["prop"]["brief"] = plan.brief;
        // The brief's materials depend on the seed, so a recipe read back needs it.
        made.doc["prop"]["seed"] = static_cast<std::int64_t>(plan.seed);
    }
    for (const std::string& slot : slots) {
        const json::Value& given = made.doc["materials"][slot];
        const std::string prefix = plan.prefix + plan.stem + "_";
        if (const auto word = word_for(made.wish, nullptr, slot)) {
            make_slot(made.materials, prefix, slot, *word, plan.board.palette, plan.seed);
            made.doc["materials"][slot] = made.materials.refs[slot];
        } else if (given.is_object() && given.find("extends") == nullptr) {
            // A material as given is written as a file of its own, with no word.
            inline_slot(made.materials, prefix, slot, given);
            made.doc["materials"][slot] = made.materials.refs[slot];
        }
    }
    return made;
}

// A saved recipe: its own file is the source and stays as it is, and the files it names under its
// own name are made again from the brief it was read from.
std::optional<Made> make_from_recipe(Session& session, const Plan& plan, const json::Value& doc,
                                     Reply& failed) {
    Made made;
    made.doc = doc;
    const json::Value* prop = doc.find("prop");
    std::string kind_name;
    if (prop != nullptr) {
        if (const json::Value* name = prop->find("kind"); name != nullptr && name->is_string()) {
            kind_name = name->as_string();
        }
    }
    const std::vector<std::string> slots = keys_of(doc.find("materials"));
    scene3d::PropKind kind = stand_in_kind(plan.stem, slots);
    bool known = false;
    if (!kind_name.empty()) {
        auto found = find_kind(session, kind_name);
        if (!found) {
            failed = param_error(found.error(), "/recipe");
            return std::nullopt;
        }
        kind = std::move(found).value();
        made.kind = kind;
        known = true;
    }
    made.wish = scene3d::read_prop_brief(plan.brief, kind);
    const json::Value* kind_slots = known ? slots_of(kind) : nullptr;
    const std::string prefix = plan.prefix + plan.stem + "_";
    for (const std::string& slot : slots) {
        const json::Value* given = doc.find("materials")->find(slot);
        const std::string path = material_path(prefix, slot);
        if (given == nullptr || !given->is_string() || given->as_string() != path) {
            continue;
        }
        // A material file that exists is source and kept as it is; only missing ones are made.
        auto text = session.read_project_file(path);
        if (!text) {
            failed = param_error(text.error(), "/recipe");
            return std::nullopt;
        }
        if (const std::optional<std::string>& contents = text.value(); contents) {
            made.materials.files[slot] = {path, *contents};
            made.materials.refs[slot] = path;
            continue;
        }
        const auto word = word_for(made.wish, kind_slots, slot);
        make_slot(made.materials, prefix, slot, word.value_or("painted"), plan.board.palette,
                  plan.seed);
    }
    return made;
}

// The saved kind's ranges: each numeric parameter a quarter either way. Whole-number values keep
// whole ends (never below 1 for a value of at least 1); when the source kind ranges the parameter,
// the range is intersected with the source kind's own.
json::Value ranges_around(const json::Value* parameters, const json::Value* source_ranges) {
    json::Value ranges = json::Object{};
    if (parameters != nullptr && parameters->is_object()) {
        for (const auto& [name, value] : parameters->as_object()) {
            if (!value.is_number()) {
                continue;
            }
            const double v = value.as_double();
            double low = std::min(v * (1.0 - kRangeShare), v * (1.0 + kRangeShare));
            double high = std::max(v * (1.0 - kRangeShare), v * (1.0 + kRangeShare));
            const bool whole = value.is_int();
            if (whole) {
                low = std::round(low);
                high = std::round(high);
                if (v >= 1.0) {
                    low = std::max(low, 1.0);
                    high = std::max(high, low);
                }
            }
            if (source_ranges != nullptr && source_ranges->is_object()) {
                if (const json::Value* given = source_ranges->find(name);
                    given != nullptr && given->is_array() && given->as_array().size() == 2 &&
                    given->as_array()[0].is_number() && given->as_array()[1].is_number()) {
                    const double s_low = given->as_array()[0].as_double();
                    const double s_high = given->as_array()[1].as_double();
                    low = std::max(low, whole ? std::ceil(s_low) : s_low);
                    high = std::min(high, whole ? std::floor(s_high) : s_high);
                }
            }
            if (whole) {
                ranges[name] = json::Array{static_cast<std::int64_t>(std::llround(low)),
                                           static_cast<std::int64_t>(std::llround(high))};
            } else {
                ranges[name] = json::Array{number_value(low), number_value(high)};
            }
        }
    }
    return ranges;
}

bool is_number_token(std::string_view token) {
    constexpr std::array<std::string_view, 12> kWords{"one",  "two", "three",  "four",
                                                      "five", "six", "seven",  "eight",
                                                      "nine", "ten", "eleven", "twelve"};
    for (const std::string_view word : kWords) {
        if (word == token) {
            return true;
        }
    }
    return !token.empty() && token.size() <= 2 &&
           std::ranges::all_of(token, [](char c) { return c >= '0' && c <= '9'; });
}

// The source kind's word key for a phrase the brief understood: the phrase itself, or the part
// after a leading number word for a count phrase ("three shelves" -> "shelves").
std::optional<std::string> kind_word_key(const json::Value& words, const std::string& phrase) {
    if (words.find(phrase) != nullptr) {
        return phrase;
    }
    const std::size_t space = phrase.find(' ');
    if (space == std::string::npos || !is_number_token(std::string_view(phrase).substr(0, space))) {
        return std::nullopt;
    }
    std::string rest = phrase.substr(space + 1);
    const json::Value* entry = words.find(rest);
    if (entry != nullptr && entry->is_object() && entry->find("count") != nullptr) {
        return rest;
    }
    return std::nullopt;
}

// The words of the source kind that the brief used, as a saved kind keeps them: parts a word
// would remove that the recipe no longer has are left out of the word (a kind's words must name
// parts its recipe has), and a word with nothing left is dropped. The extras the rest add come
// along.
void keep_words(const Made& made, json::Value& prop) {
    if (!made.kind) {
        return;
    }
    const json::Value* source = made.kind->recipe.find("prop");
    const json::Value* words = source != nullptr ? source->find("words") : nullptr;
    if (words == nullptr || !words->is_object()) {
        return;
    }
    std::vector<std::string> present;
    if (const json::Value* parts = made.doc.find("parts"); parts != nullptr) {
        for (const json::Value& part : parts->as_array()) {
            if (const json::Value* name = part.find("name"); name != nullptr) {
                present.push_back(name->as_string());
            }
        }
    }
    const auto is_present = [&present](const std::string& name) {
        return std::ranges::find(present, name) != present.end();
    };
    json::Value kept = json::Object{};
    json::Value extras = json::Object{};
    for (const std::string& phrase : made.wish.understood) {
        const std::optional<std::string> found_key = kind_word_key(*words, phrase);
        if (!found_key) {
            continue;
        }
        const std::string& key = *found_key;
        const json::Value* word = words->find(key);
        if (word == nullptr) {
            continue;
        }
        json::Value copy = *word;
        json::Object& fields = copy.as_object();
        if (const auto remove = fields.find("remove"); remove != fields.end()) {
            std::erase_if(remove->second.as_array(),
                          [&](const json::Value& name) { return !is_present(name.as_string()); });
            if (remove->second.as_array().empty()) {
                fields.erase(remove);
            }
        }
        if (const auto add = fields.find("add"); add != fields.end()) {
            if (const json::Value* from = source->find("extras"); from != nullptr) {
                for (const json::Value& name : add->second.as_array()) {
                    if (const json::Value* extra = from->find(name.as_string()); extra != nullptr) {
                        extras[name.as_string()] = *extra;
                    }
                }
            }
        }
        if (!fields.empty()) {
            kept[key] = std::move(copy);
        }
    }
    if (!kept.as_object().empty()) {
        prop["words"] = std::move(kept);
    }
    if (!extras.as_object().empty()) {
        prop["extras"] = std::move(extras);
    }
}

// The recipe `save_kind` writes: the recipe with its materials inline and a prop block that makes
// it a kind. Fails with the message of the first thing a kind can't have.
Result<json::Value> saved_kind(const std::string& name, const Made& made, const json::Value& doc,
                               std::size_t triangles, const Board& board,
                               const scene3d::ModelReader& read) {
    json::Value out = doc;
    if (json::Value* materials = out.find("materials"); materials != nullptr) {
        for (auto& [slot, material] : materials->as_object()) {
            if (!material.is_string()) {
                continue;
            }
            auto text = read(material.as_string());
            if (!text) {
                return text.error();
            }
            auto file = json::parse(text.value());
            if (!file) {
                return make_error(ErrorCode::InvalidArgument,
                                  material.as_string() + ": " + file.error().message);
            }
            file.value().as_object().erase("format");
            material = std::move(file).value();
        }
    }
    json::Value prop;
    prop["group"] = "project";
    const std::vector<std::string> slots = keys_of(out.find("materials"));
    json::Value slot_words = json::Object{};
    for (const std::string& slot : slots) {
        const auto word = made.materials.words.find(slot);
        std::optional<std::string> chosen;
        if (word != made.materials.words.end()) {
            chosen = word->second;
        } else if (made.kind) {
            chosen = word_for(made.wish, slots_of(*made.kind), slot);
        }
        slot_words[slot] = chosen ? json::Value(*chosen) : json::Value();
    }
    prop["slots"] = std::move(slot_words);
    std::string primary = slots.empty() ? std::string() : slots.front();
    if (made.kind) {
        if (const json::Value* source = made.kind->recipe.find("prop"); source != nullptr) {
            if (const json::Value* given = source->find("primary");
                given != nullptr && given->is_string()) {
                primary = given->as_string();
            }
        }
    }
    if (!primary.empty()) {
        prop["primary"] = primary;
    }
    const json::Value* source_ranges = nullptr;
    if (made.kind) {
        if (const json::Value* source = made.kind->recipe.find("prop"); source != nullptr) {
            source_ranges = source->find("ranges");
        }
    }
    prop["ranges"] = ranges_around(out.find("parameters"), source_ranges);
    keep_words(made, prop);
    out["prop"] = std::move(prop);
    const json::Value* checks = out.find("checks");
    if (checks == nullptr || checks->find("max_triangles") == nullptr) {
        const std::int64_t most =
            board.budget ? board.budget->most
                         : std::max<std::int64_t>(1000, 2 * static_cast<std::int64_t>(triangles));
        out["checks"]["max_triangles"] = most;
    }
    if (auto kind = scene3d::parse_prop_kind(name, out); !kind) {
        return kind.error();
    }
    return out;
}

// ---- variants ----

// A variant as the reply lists it: its name and what its brief made of.
struct Variant {
    std::string name;
    std::vector<std::string> understood;
    std::vector<std::string> ignored;
};

std::vector<std::string> part_names(const json::Value& doc) {
    std::vector<std::string> out;
    if (const json::Value* parts = doc.find("parts"); parts != nullptr && parts->is_array()) {
        for (const json::Value& part : parts->as_array()) {
            if (const json::Value* name = part.find("name"); name != nullptr && name->is_string()) {
                out.push_back(name->as_string());
            }
        }
    }
    return out;
}

std::string joined(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& word : words) {
        out += (out.empty() ? "" : " ") + word;
    }
    return out;
}

// The brief of a variant laid over the base's: its leans, counts, removes and slot materials.
// Its add and condition words are not in `own`, which is read from the words kept.
scene3d::PropWish laid_over(const scene3d::PropWish& base, const scene3d::PropWish& own) {
    scene3d::PropWish wish = base;
    for (const auto& [name, fraction] : own.leans) {
        wish.leans.insert_or_assign(name, fraction);
    }
    for (const auto& [name, count] : own.counts) {
        wish.counts.insert_or_assign(name, count);
    }
    for (const std::string& name : own.remove) {
        if (std::ranges::find(wish.remove, name) == wish.remove.end()) {
            wish.remove.push_back(name);
        }
    }
    for (const auto& [slot, word] : own.slot_materials) {
        wish.slot_materials.insert_or_assign(slot, word);
    }
    return wish;
}

// The form of a variant: the difference its recipe makes over the base's. A form can only change
// parameters and materials and remove parts.
json::Value variant_form(const Plan& plan, const Made& made, const scene3d::PropKind& kind,
                         const scene3d::PropWish& wish, const json::Value& variant) {
    json::Value form = json::Object{};
    const json::Value* base_parameters = made.doc.find("parameters");
    const json::Value* parameters = variant.find("parameters");
    if (parameters != nullptr && parameters->is_object()) {
        for (const auto& [name, value] : parameters->as_object()) {
            const json::Value* was =
                base_parameters != nullptr ? base_parameters->find(name) : nullptr;
            if (was == nullptr || !(*was == value)) {
                form["parameters"][name] = value;
            }
        }
    }
    const std::vector<std::string> kept = part_names(variant);
    for (const std::string& name : part_names(made.doc)) {
        if (std::ranges::find(kept, name) == kept.end()) {
            form["parts"][name] = json::Value();
        }
    }
    const json::Value* slots = slots_of(kind);
    for (const auto& entry : made.materials.files) {
        const std::string& slot = entry.first;
        const auto word = word_for(wish, slots, slot);
        const auto was = made.materials.words.find(slot);
        if (!word || (was != made.materials.words.end() && *word == was->second)) {
            continue;
        }
        json::Value material = scene3d::prop_material(*word, plan.board.palette, plan.seed);
        material.as_object().erase("format");
        // The form is laid over the base's material, which may have what this one leaves at its
        // default, so the fields a material file leaves out are written.
        for (const auto& [field, fallback] :
             {std::pair<std::string_view, double>{"roughness", 1.0}, {"metallic", 0.0}}) {
            if (material.find(field) == nullptr) {
                material[std::string(field)] = fallback;
            }
        }
        form["materials"][slot] = std::move(material);
    }
    return form;
}

// The variants the params list, each a form of the recipe made as the brief says. A variant
// whose words lean nothing draws the parameters again with seed + 1 + its index. The forms are
// put in the recipe; nothing is built here.
std::optional<std::vector<Variant>> make_variants(const Plan& plan, const json::Value& params,
                                                  Made& made, Reply& failed) {
    std::vector<Variant> out;
    const json::Array& briefs = params.find("variants")->as_array();
    for (std::size_t i = 0; i < briefs.size(); ++i) {
        const std::string& brief = briefs[i].as_string();
        const std::string at = "/variants/" + std::to_string(i);
        if (!has_letter_or_digit(brief)) {
            failed = param_error(code::kInvalidParams, at, "a variant needs a letter or a digit");
            return std::nullopt;
        }
        Variant variant;
        variant.name = slug(brief);
        for (std::size_t before = 0; before < out.size(); ++before) {
            if (out[before].name == variant.name) {
                failed = param_error(code::kInvalidParams, at,
                                     quoted(brief) + " makes the variant " + quoted(variant.name) +
                                         " that /variants/" + std::to_string(before) + " made");
                return std::nullopt;
            }
        }
        json::Value form = json::Object{};
        if (made.kind) {
            const scene3d::PropWish read = scene3d::read_prop_brief(brief, *made.kind);
            // A form can't add parts, and a variant shares the base's paint, so the phrases that
            // add or age are left out; the rest are read again alone.
            std::vector<std::string> kept;
            for (const std::string& phrase : read.understood) {
                const scene3d::PropWish alone = scene3d::read_prop_brief(phrase, *made.kind);
                if (!alone.add.empty() || alone.condition) {
                    variant.ignored.push_back(phrase);
                } else {
                    variant.understood.push_back(phrase);
                    kept.push_back(phrase);
                }
            }
            variant.ignored.insert(variant.ignored.end(), read.ignored.begin(), read.ignored.end());
            const scene3d::PropWish own = scene3d::read_prop_brief(joined(kept), *made.kind);
            const scene3d::PropWish wish = laid_over(made.wish, own);
            const bool leans = !own.leans.empty() || !own.counts.empty();
            const std::uint64_t seed = leans ? plan.seed : plan.seed + 1 + i;
            auto recipe = scene3d::make_prop_recipe(*made.kind, wish, seed);
            if (!recipe) {
                failed = param_error(recipe.error(), at);
                return std::nullopt;
            }
            form = variant_form(plan, made, *made.kind, wish, recipe.value());
        } else {
            // A prop made of parts has no kind to read a brief for: its words mean nothing.
            const scene3d::PropWish read = scene3d::read_prop_brief(
                brief, stand_in_kind(plan.stem, keys_of(made.doc.find("materials"))));
            variant.ignored = read.understood;
            variant.ignored.insert(variant.ignored.end(), read.ignored.begin(), read.ignored.end());
        }
        made.doc["variants"][variant.name] = std::move(form);
        out.push_back(std::move(variant));
    }
    return out;
}

json::Value variants_value(const std::vector<Variant>& variants) {
    json::Array out;
    for (const Variant& variant : variants) {
        json::Value entry;
        entry["name"] = variant.name;
        entry["understood"] = text_list(variant.understood);
        entry["ignored"] = text_list(variant.ignored);
        out.push_back(std::move(entry));
    }
    return out;
}

// ---- the .glb, its paint and the prefab ----

// What export asks for.
struct Exports {
    bool glb = true;
    bool prefab = true;
};

// A file made and not yet staged, as the reply lists it.
using FileEntry = std::pair<std::string, std::string>;

// The slots' materials as prop_paint takes them.
std::map<std::string, json::Value> slot_documents(const Materials& materials) {
    std::map<std::string, json::Value> out;
    for (const auto& [slot, file] : materials.files) {
        if (auto doc = json::parse(file.bytes); doc) {
            out[slot] = std::move(doc).value();
        }
    }
    return out;
}

// The slots' materials of a variant, as prop_paint takes them: the base's, with the materials the
// variant's form changes laid over (a form material is fields over the base's, or extends a file).
std::map<std::string, json::Value> variant_slot_documents(const Made& made, const std::string& form,
                                                          const scene3d::ModelReader& read) {
    std::map<std::string, json::Value> out = slot_documents(made.materials);
    const json::Value* forms = made.doc.find("variants");
    const json::Value* entry = forms != nullptr ? forms->find(form) : nullptr;
    const json::Value* changed = entry != nullptr ? entry->find("materials") : nullptr;
    if (changed == nullptr || !changed->is_object()) {
        return out;
    }
    const auto file_document = [&read](const std::string& path) -> std::optional<json::Value> {
        auto text = read(path);
        if (!text) {
            return std::nullopt;
        }
        auto doc = json::parse(text.value());
        if (!doc) {
            return std::nullopt;
        }
        return std::move(doc).value();
    };
    for (const auto& [slot, material] : changed->as_object()) {
        json::Value merged = json::Object{};
        if (const auto was = out.find(slot); was != out.end()) {
            merged = was->second;
        }
        if (material.is_string()) {
            if (auto doc = file_document(material.as_string())) {
                merged = std::move(*doc);
            }
        } else if (material.is_object()) {
            if (const json::Value* extends = material.find("extends");
                extends != nullptr && extends->is_string()) {
                if (auto doc = file_document(extends->as_string())) {
                    merged = std::move(*doc);
                }
            }
            for (const auto& [field, value] : material.as_object()) {
                if (field != "extends") {
                    merged[field] = value;
                }
            }
        }
        out.insert_or_assign(slot, std::move(merged));
    }
    return out;
}

// The stack without the layers that mask a material the model lacks: recipes merge the surfaces
// whose materials are equal into one named after the first slot, and a mask naming another
// material fails the bake. The slot that merged away has the same fields, so nothing is lost.
json::Value pruned_stack(const json::Value& stack, const scene3d::Model& model) {
    json::Value out = stack;
    json::Value* layers = out.find("layers");
    if (layers == nullptr || !layers->is_array()) {
        return out;
    }
    std::erase_if(layers->as_array(), [&model](const json::Value& layer) {
        const json::Value* mask = layer.find("mask");
        const json::Value* name = mask != nullptr ? mask->find("material") : nullptr;
        return name != nullptr && name->is_string() &&
               std::ranges::none_of(model.materials, [&](const scene3d::ModelMaterial& material) {
                   return material.name == name->as_string();
               });
    });
    return out;
}

// What painting a model made: the files, and where a problem is.
struct Painted {
    std::vector<FileEntry> files;
    std::string at;
    std::optional<Error> error;
};

// Where a problem of painting a model is pointed, and what its message starts with.
struct PaintSite {
    std::string bake_at;  // the bake's own failures
    std::string other_at; // loading, cleaning up and writing
    std::string prefix;
};

// The model at `path`, cleaned up for painting (every surface unwrapped into one atlas, convex
// collision), baked with `stack` over it into textures and a material named <stem>_..., its
// surfaces given that material, and written as the .glb `out`. The textures are read back from
// what the bake made, since none is staged yet.
Painted paint_model(Session& session, Session& stage, const std::string& path,
                    const json::Value& stack, bool prune, const std::string& stem,
                    const std::string& out, const PaintSite& site) {
    Painted painted;
    const auto fail = [&painted, &site](const std::string& at, const Error& error) {
        painted.at = at;
        painted.error = error;
        painted.error->message = site.prefix + error.message;
        return std::move(painted);
    };
    timing_tick("paint_model start", out);
    auto loaded = stage.assets().load<scene3d::Model>(path);
    if (!loaded) {
        return fail(site.other_at, loaded.error());
    }
    scene3d::Model model = *loaded.value();
    timing_tick("paint_model loaded", out);
    CleanupRequest request;
    request.options.replace_uvs = true;
    request.options.collision = "convex";
    scene3d::CleanupReport report;
    if (const Reply cleaned = clean_up(request, model, "", "", report); !cleaned.ok) {
        return fail(site.other_at, make_error(ErrorCode::InvalidArgument, cleaned.message));
    }
    timing_tick("paint_model cleaned", out);
    auto baked = bake_paint(session, model, prune ? pruned_stack(stack, model) : stack, stem);
    timing_tick("paint_model baked", out);
    if (!baked) {
        return fail(site.bake_at, baked.error());
    }
    std::optional<json::Value> material;
    for (PaintBakeFile& file : baked.value()) {
        if (file.path.ends_with(scene3d::kStandardMaterialSuffix)) {
            if (auto doc = json::parse(file.bytes); doc) {
                material = std::move(doc).value();
            }
        }
        painted.files.emplace_back(std::move(file.path), std::move(file.bytes));
    }
    if (!material) {
        return fail(site.bake_at, make_error(ErrorCode::Unknown, "the bake made no material"));
    }
    auto surface = scene3d::parse_standard_material(*material);
    if (!surface) {
        return fail(site.bake_at, surface.error());
    }
    // Every surface draws the baked material, which holds the paint of every slot.
    model.materials.clear();
    model.images.clear();
    scene3d::ModelMaterial baked_material;
    // Named after the file, without the folder.
    const std::size_t slash = stem.rfind('/');
    baked_material.name = stem.substr(slash == std::string::npos ? 0 : slash + 1);
    baked_material.standard = std::move(surface).value();
    model.materials.push_back(std::move(baked_material));
    for (scene3d::ModelMesh& mesh : model.meshes) {
        for (scene3d::ModelSurface& each : mesh.surfaces) {
            each.material = 0;
        }
    }
    const scene3d::ModelReader project = project_reader(session);
    const scene3d::ModelReader reader = [&painted, &project](std::string_view file) {
        for (const FileEntry& made : painted.files) {
            if (made.first == file) {
                return Result<std::string>(made.second);
            }
        }
        return project(file);
    };
    auto glb = scene3d::write_glb(model, out, reader);
    if (!glb) {
        return fail(site.other_at, glb.error());
    }
    painted.files.emplace_back(out, std::move(glb).value());
    timing_tick("paint_model glb written", out);
    return painted;
}

// The text of the prop's prefab: one entity with a Transform3D and a Model3D drawing `mesh`.
// The recipe's collision part makes physics3d give it a static body.
Result<std::string> prop_prefab(const Session& session, const std::string& mesh,
                                const std::string& file) {
    world::World scratch(session.components());
    auto made = scratch.create("prop");
    if (!made) {
        return made.error();
    }
    auto& ecs = scratch.ecs();
    ecs.emplace<world::Transform3D>(made.value());
    world::Model3D model;
    model.mesh = mesh;
    ecs.emplace<world::Model3D>(made.value(), std::move(model));
    return prefab_text(session, scratch, made.value(), file);
}

Reply prop_generate(Session& session, const json::Value& params) {
    timing_tick("prop_generate start", json::write(params));
    const json::Value* kind_param = params.find("kind");
    const json::Value* parts_param = params.find("parts");
    const json::Value* recipe_param = params.find("recipe");
    const std::string brief =
        params.find("brief") != nullptr ? params.find("brief")->as_string() : std::string();

    // Exactly one of kind, parts and recipe.
    const int given = (kind_param != nullptr ? 1 : 0) + (parts_param != nullptr ? 1 : 0) +
                      (recipe_param != nullptr ? 1 : 0);
    if (given == 0) {
        if (params.find("brief") != nullptr) {
            return param_error(code::kInvalidParams, "/brief",
                               "a brief alone needs a kind, parts, or ai.recipe or ai.model");
        }
        return param_error(code::kInvalidParams, "/kind", "give one of kind, parts or recipe");
    }
    if (given > 1) {
        return param_error(code::kInvalidParams, recipe_param != nullptr ? "/recipe" : "/parts",
                           "give one of kind, parts or recipe, not more");
    }
    if (const json::Value* save = params.find("save_kind"); save != nullptr) {
        const std::string& name = save->as_string();
        // The schema's pattern, which the validator doesn't check.
        if (!std::ranges::all_of(name, [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
            })) {
            return param_error(code::kInvalidParams, "/save_kind",
                               quoted(name) + " must match ^[a-z0-9_]+$");
        }
    }
    Plan plan;
    plan.source = Source::Recipe;
    if (kind_param != nullptr) {
        plan.source = Source::Kind;
    } else if (parts_param != nullptr) {
        plan.source = Source::Parts;
    }
    for (const std::string_view field : {"parameters", "materials", "points"}) {
        if (plan.source != Source::Parts && params.find(field) != nullptr) {
            return param_error(code::kInvalidParams, "/" + std::string(field),
                               std::string(field) + " go with parts");
        }
    }
    if (plan.source == Source::Recipe) {
        for (const std::string_view field : {"brief", "seed"}) {
            if (params.find(field) != nullptr) {
                return param_error(code::kInvalidParams, "/" + std::string(field),
                                   "a recipe keeps the brief and seed it was made with");
            }
        }
    }
    if (plan.source == Source::Recipe && params.find("variants") != nullptr) {
        return param_error(code::kInvalidParams, "/variants",
                           "edit the recipe's variants instead: they are forms in the recipe");
    }
    Exports exports;
    if (const json::Value* listed = params.find("export"); listed != nullptr) {
        const auto names = [&listed](std::string_view name) {
            return std::ranges::any_of(listed->as_array(), [name](const json::Value& each) {
                return each.is_string() && each.as_string() == name;
            });
        };
        if (!names("recipe")) {
            return param_error(code::kInvalidParams, "/export",
                               "export always includes recipe: the other files are made from it");
        }
        exports.glb = names("glb");
        exports.prefab = names("prefab");
    }
    plan.brief = brief;
    plan.seed = params.find("seed") != nullptr
                    ? static_cast<std::uint64_t>(params.find("seed")->as_int())
                    : 0U;

    // Where it goes.
    std::optional<json::Value> saved;
    std::string saved_text;
    if (plan.source == Source::Recipe) {
        const std::string& path = recipe_param->as_string();
        if (!path.ends_with(kRecipeSuffix) || path.size() == kRecipeSuffix.size()) {
            return param_error(code::kInvalidParams, "/recipe",
                               quoted(path) + " must end in " + std::string(kRecipeSuffix));
        }
        if (auto full = session.resolve_path(path); !full) {
            return param_error(full.error(), "/recipe");
        }
        plan.recipe_path = path;
        const std::size_t slash = path.rfind('/');
        plan.folder = slash == std::string::npos ? std::string() : path.substr(0, slash);
        plan.stem = path.substr(slash == std::string::npos ? 0 : slash + 1);
        plan.stem.resize(plan.stem.size() - kRecipeSuffix.size());
        if (const json::Value* name = params.find("name");
            name != nullptr && slug(name->as_string()) != plan.stem) {
            return param_error(code::kInvalidParams, "/name",
                               quoted(name->as_string()) + " doesn't name " + quoted(path) +
                                   ", whose name is " + quoted(plan.stem));
        }
        if (const json::Value* out = params.find("out");
            out != nullptr && folder_of(out->as_string()) != plan.folder) {
            return param_error(code::kInvalidParams, "/out",
                               quoted(out->as_string()) + " isn't the folder of " + quoted(path));
        }
        auto text = session.read_project_file(path);
        if (!text) {
            return param_error(text.error(), "/recipe");
        }
        if (!text.value()) {
            return param_error(code::kNotFound, "/recipe", "no file " + quoted(path));
        }
        saved_text = *text.value();
        auto doc = json::parse(saved_text);
        if (!doc) {
            return param_error(doc.error(), "/recipe");
        }
        saved = std::move(doc).value();
        // The brief and seed it was made with; none when its prop block holds none.
        plan.brief.clear();
        plan.seed = 0;
        if (const json::Value* prop = saved->find("prop"); prop != nullptr) {
            if (const json::Value* seed = prop->find("seed"); seed != nullptr && seed->is_int()) {
                plan.seed = static_cast<std::uint64_t>(seed->as_int());
            }
            if (const json::Value* from = prop->find("brief");
                from != nullptr && from->is_string()) {
                plan.brief = from->as_string();
            }
        }
    } else {
        const json::Value* name = params.find("name");
        if (name == nullptr) {
            return param_error(code::kInvalidParams, "/name",
                               "a name is needed with " +
                                   std::string(plan.source == Source::Kind ? "kind" : "parts"));
        }
        if (!has_letter_or_digit(name->as_string())) {
            return param_error(code::kInvalidParams, "/name", "a name needs a letter or a digit");
        }
        plan.stem = slug(name->as_string());
        plan.folder = folder_of(params.find("out") != nullptr ? params.find("out")->as_string()
                                                              : std::string(kDefaultOut));
        plan.recipe_path =
            (plan.folder.empty() ? "" : plan.folder + "/") + plan.stem + std::string(kRecipeSuffix);
        if (auto full = session.resolve_path(plan.recipe_path); !full) {
            return param_error(full.error(), "/out");
        }
    }
    plan.prefix = plan.folder.empty() ? std::string() : plan.folder + "/";
    plan.board = board_for(session, plan.recipe_path);

    // What it is made of.
    Reply failed;
    std::optional<Made> made;
    if (plan.source == Source::Kind) {
        made = make_from_kind(session, plan, params, failed);
    } else if (plan.source == Source::Parts) {
        made = make_from_parts(plan, params, failed);
    } else {
        made = make_from_recipe(session, plan, *saved, failed);
    }
    if (!made) {
        return failed;
    }
    std::vector<Variant> variants;
    if (params.find("variants") != nullptr) {
        auto made_variants = make_variants(plan, params, *made, failed);
        if (!made_variants) {
            return failed;
        }
        variants = std::move(*made_variants);
    }

    // The files it names that this command writes are read from here, as the build needs them.
    std::map<std::string, std::string> pending;
    for (const auto& [slot, file] : made->materials.files) {
        pending[file.path] = file.bytes;
    }
    const scene3d::ModelReader project = project_reader(session);
    const scene3d::ModelReader read = [&](std::string_view path) -> Result<std::string> {
        if (const auto found = pending.find(std::string(path)); found != pending.end()) {
            return found->second;
        }
        return project(path);
    };

    // Checked and built, with the collision a recipe of parts lacks fit to what it builds.
    const std::size_t given_parts =
        made->doc.find("parts") != nullptr ? made->doc.find("parts")->as_array().size() : 0;
    std::vector<std::string> variant_names;
    variant_names.reserve(variants.size());
    for (const Variant& variant : variants) {
        variant_names.push_back(variant.name);
    }
    const Pointer pointer{plan.source, given_parts, std::move(variant_names)};
    auto built = build_recipe(made->doc, plan.recipe_path, read, pointer, failed);
    if (!built) {
        return failed;
    }
    const scene3d::ModelSummary summary = built->summary;
    if (summary.triangles == 0) {
        if (plan.source == Source::Parts) {
            if (only_collides(made->doc)) {
                return param_error(code::kInvalidParams, "/parts",
                                   "draws nothing: every part only collides");
            }
            if (const auto part = emptied_part(made->doc, plan.recipe_path, read)) {
                return param_error(code::kInvalidParams, "/parts/" + std::to_string(*part),
                                   "builds to nothing: what it subtracts leaves no surface");
            }
        }
        return pointer("", "the recipe builds to nothing");
    }
    if (plan.source == Source::Parts && !has_collision(made->doc)) {
        made->doc["parts"].as_array().push_back(collision_part(summary.bounds));
        const Pointer collision{Source::Parts, given_parts};
        auto model = scene3d::load_model(json::write(made->doc), plan.recipe_path, read);
        if (!model) {
            return collision("/parts/" + std::to_string(given_parts), model.error().message);
        }
    }
    // The budget: the storyboard's, else the recipe's own.
    std::optional<std::int64_t> most;
    std::string budget_by = "its checks.max_triangles";
    if (plan.board.budget) {
        most = plan.board.budget->most;
        budget_by = plan.board.budget->id;
    } else if (const json::Value* checks = made->doc.find("checks"); checks != nullptr) {
        if (const json::Value* limit = checks->find("max_triangles");
            limit != nullptr && limit->is_int()) {
            most = limit->as_int();
        }
    }
    if (most) {
        if (static_cast<std::int64_t>(summary.triangles) > *most) {
            return pointer("", "builds " + std::to_string(summary.triangles) +
                                   " triangles, over the " + std::to_string(*most) + " that " +
                                   budget_by + " allows");
        }
        const std::vector<std::string> forms = scene3d::recipe_forms(made->doc, "variants");
        if (!forms.empty()) {
            const std::string doc_text = json::write(made->doc);
            const json::Array* variant_briefs =
                plan.source != Source::Recipe && params.find("variants") != nullptr
                    ? &params.find("variants")->as_array()
                    : nullptr;
            for (const std::string& form : forms) {
                auto variant_model =
                    scene3d::load_model(doc_text, plan.recipe_path + "::" + form, read);
                if (!variant_model) {
                    return pointer("/variants/" + form, variant_model.error().message);
                }
                const std::size_t variant_triangles =
                    scene3d::summarize(variant_model.value()).triangles;
                if (static_cast<std::int64_t>(variant_triangles) > *most) {
                    std::string label = form;
                    if (variant_briefs != nullptr) {
                        const auto found = std::ranges::find(pointer.variants, form);
                        if (found != pointer.variants.end()) {
                            const auto index = static_cast<std::size_t>(
                                std::distance(pointer.variants.begin(), found));
                            if (index < variant_briefs->size()) {
                                label = (*variant_briefs)[index].as_string();
                            }
                        }
                    }
                    return pointer("/variants/" + form,
                                   "variant " + quoted(label) + " builds " +
                                       std::to_string(variant_triangles) + " triangles, over the " +
                                       std::to_string(*most) + " that " + budget_by + " allows");
                }
            }
        }
    }

    // Every file's bytes, before any is staged.
    std::vector<FileEntry> output;
    output.emplace_back(plan.recipe_path,
                        plan.source == Source::Recipe ? saved_text : json::write(made->doc));
    for (const auto& [slot, file] : made->materials.files) {
        output.emplace_back(file.path, file.bytes);
    }
    if (const json::Value* save = params.find("save_kind"); save != nullptr) {
        // A kind keeps no variants: they are this prop's forms.
        json::Value kind_doc = made->doc;
        kind_doc.as_object().erase("variants");
        auto kind =
            saved_kind(save->as_string(), *made, kind_doc, summary.triangles, plan.board, read);
        if (!kind) {
            return param_error(kind.error(), "/save_kind");
        }
        output.emplace_back(std::string(kKindFolder) + save->as_string() +
                                std::string(kRecipeSuffix),
                            json::write(kind.value()));
    }

    // The files that follow are made on a stage that reads what this command has made and not
    // staged yet, so the model they load is the recipe as it will be written.
    SessionOptions stage_files = stage_options_seeing(session);
    for (const auto& [path, bytes] : output) {
        stage_files.files.insert_or_assign(path, bytes);
    }
    Session stage(session.components(), session.commands(), std::move(stage_files));
    const std::string stem_path = plan.prefix + plan.stem;
    const std::string paint_path = stem_path + std::string(kPaintSuffix);
    const std::string glb_path = stem_path + std::string(kGlbSuffix);

    // The paint stack: one an agent tuned, with recipe, else the brief's own when it reads a
    // condition word.
    std::optional<json::Value> stack;
    std::string paint_text;
    if (plan.source == Source::Recipe) {
        auto text = session.read_project_file(paint_path);
        if (!text) {
            return param_error(text.error(), "/recipe");
        }
        if (const std::optional<std::string>& contents = text.value(); contents) {
            auto doc = json::parse(*contents);
            if (!doc) {
                return param_error(
                    make_error(ErrorCode::InvalidArgument, paint_path + ": " + doc.error().message),
                    "/recipe");
            }
            stack = std::move(doc).value();
            paint_text = *contents;
        }
    }
    const bool tuned = stack.has_value();
    const bool from_recipe = plan.source == Source::Recipe;
    // Painted: the brief read a condition word, or the stack is one an agent has. The stack and
    // the textures are files of the .glb, so they are made only when it is.
    const bool painted = tuned || made->wish.condition.has_value();
    if (!stack && painted && exports.glb) {
        stack = scene3d::prop_paint(made->wish, plan.recipe_path, slot_documents(made->materials));
        if (stack) {
            auto base = stage.assets().load<scene3d::Model>(plan.recipe_path);
            if (!base) {
                return param_error(base.error(), from_recipe ? "/recipe" : "/brief");
            }
            stack = pruned_stack(*stack, *base.value());
            paint_text = json::write(*stack);
        }
    }
    // Only the base's stack is a file: one an agent tuned covers the base alone.
    if (stack && exports.glb) {
        output.emplace_back(paint_path, paint_text);
    }

    // The .glb of the recipe and, when painted, of each variant, drawn with the paint's textures.
    std::string mesh = plan.recipe_path;
    if (exports.glb) {
        if (stack) {
            // A problem of the base's bake is in what made its stack: the brief, or with recipe
            // the file, which the message names when it is the agent's.
            const PaintSite base_site{from_recipe ? "/recipe" : "/brief", "/export",
                                      tuned ? paint_path + ": " : std::string()};
            Painted done = paint_model(session, stage, plan.recipe_path, *stack, !tuned, stem_path,
                                       glb_path, base_site);
            if (done.error) {
                return param_error(*done.error, done.at);
            }
            std::ranges::move(done.files, std::back_inserter(output));
            // Each variant shares the base's condition and is painted from its own materials,
            // with a stack made fresh and pruned against its own model.
            const std::vector<std::string> forms = scene3d::recipe_forms(made->doc, "variants");
            for (const std::string& form : forms) {
                std::string path = plan.recipe_path;
                path += "::";
                path += form;
                std::string stem = stem_path;
                stem += ".";
                stem += form;
                const std::string out_path = stem + std::string(kGlbSuffix);
                // A form the params made is at its index; the recipe's own forms are its to edit.
                std::string at = "/recipe";
                if (!from_recipe) {
                    const auto index = std::ranges::find(pointer.variants, form);
                    at = "/variants/" +
                         std::to_string(std::distance(pointer.variants.begin(), index));
                }
                const auto variant_stack = scene3d::prop_paint(
                    made->wish, path, variant_slot_documents(*made, form, read));
                if (!variant_stack) {
                    // The base is painted by a file alone: no condition word says how to age this.
                    auto glb = build_glb(stage, path, out_path);
                    if (!glb) {
                        return param_error(glb.error(), at);
                    }
                    output.emplace_back(out_path, std::move(glb.value().bytes));
                    continue;
                }
                Painted variant_done =
                    paint_model(session, stage, path, *variant_stack, true, stem, out_path,
                                PaintSite{at, at, "variant " + quoted(form) + ": "});
                if (variant_done.error) {
                    return param_error(*variant_done.error, variant_done.at);
                }
                std::ranges::move(variant_done.files, std::back_inserter(output));
            }
            mesh = glb_path;
        } else {
            auto glb = build_glb(stage, plan.recipe_path, glb_path);
            if (!glb) {
                return param_error(glb.error(), "/export");
            }
            output.emplace_back(glb_path, std::move(glb.value().bytes));
        }
    }
    if (exports.prefab) {
        const std::string prefab_path = stem_path + std::string(kPrefabSuffix);
        auto prefab = prop_prefab(session, mesh, prefab_path);
        if (!prefab) {
            return param_error(prefab.error(), "/export");
        }
        output.emplace_back(prefab_path, std::move(prefab).value());
    }

    json::Array written;
    for (const auto& [path, bytes] : output) {
        written.push_back(file_entry(path, bytes));
    }
    for (auto& [path, bytes] : output) {
        if (plan.source == Source::Recipe && path == plan.recipe_path) {
            continue;
        }
        if (auto staged = stage_with_undo(session, path, std::move(bytes)); !staged) {
            return Reply::failure(staged.error());
        }
    }

    json::Value result;
    result["recipe"] = plan.recipe_path;
    if (made->kind) {
        result["kind"] = made->kind->name;
    }
    result["understood"] = text_list(made->wish.understood);
    result["ignored"] = text_list(made->wish.ignored);
    const scene3d::Bounds& box = summary.bounds;
    result["size"] = vector_value(
        to_float(Vec3{box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z}), false);
    result["triangles"] = static_cast<std::int64_t>(summary.triangles);
    result["painted"] = painted;
    if (plan.source == Source::Recipe) {
        // The forms the recipe has: what they understood was the author's own.
        for (const std::string& form : scene3d::recipe_forms(made->doc, "variants")) {
            variants.push_back({form, {}, {}});
        }
    }
    result["variants"] = variants_value(variants);
    result["files"] = std::move(written);
    return Reply::success(std::move(result));
}

} // namespace

void register_prop_commands(Registry& registry) {
    using enum Capability;
    json::Value seed = property("integer", "Draws the parameters the brief leaves open, and the "
                                           "materials' small differences. Default 0.");
    seed["minimum"] = 0;
    seed["maximum"] = 4294967295;
    json::Value save_kind = property("string", "Also save the recipe as a kind, props/kinds/"
                                               "<save_kind>.model.json, whose ranges are a "
                                               "quarter either way of its parameters.");
    save_kind["pattern"] = "^[a-z0-9_]+$";
    save_kind["minLength"] = 1;
    json::Value parts = property("array", "Recipe parts (the .model.json schema's) to build "
                                          "the prop from. A collision box is added unless a "
                                          "part ends in -col, -colonly, -convcol or "
                                          "-convcolonly.");
    parts["items"] = json::Object{{"type", "object"}};
    parts["minItems"] = 1;
    json::Value points = property("array", "With parts: attachment points, as the recipe's.");
    points["items"] = json::Object{{"type", "object"}};
    json::Value exported =
        property("array", "What to write: recipe (the .model.json and its material files, always "
                          "included), glb (the model as a .glb; painted when the brief reads a "
                          "condition word, with baked textures and a .glb for each variant) and "
                          "prefab (a 3D prefab of it). Default all three.");
    exported["items"] =
        json::Object{{"type", "string"}, {"enum", json::Array{"recipe", "glb", "prefab"}}};
    exported["minItems"] = 1;
    json::Value variants = property("array", "Up to 8 briefs, each a word or phrase such as "
                                             "\"broken\" or \"small\": each is a variant of "
                                             "the recipe, a form named after its slug "
                                             "(<recipe>::<name>) that changes parameters, "
                                             "materials and removes parts. A variant that leans "
                                             "no parameter is the base drawn again with another "
                                             "seed. Not with recipe.");
    variants["items"] = json::Object{{"type", "string"}, {"minLength", 1}};
    variants["minItems"] = 1;
    variants["maxItems"] = 8;
    registry.add({
        .name = "prop.generate",
        .description =
            "Makes a prop recipe (.model.json) and its materials from a kind, parts, or an "
            "existing recipe, with optional variants, painted .glb and 3D prefab. See "
            "docs/reference/commands.md#propgenerate.",
        .capabilities = {Read, Edit, Filesystem},
        .effect = Effect::Edit,
        .params = params_schema(
            {{"name", text_property("The prop's name; its file is <out>/<name as a lowercase "
                                    "slug>.model.json. Needed with kind or parts.")},
             {"kind", text_property("A prop kind: crate, barrel, chest, sack, pot, table, chair, "
                                    "stool, shelf, bed, lamp_post, lantern, sign, fence_segment, "
                                    "rock, stump, or one saved in props/kinds/.")},
             {"parts", std::move(parts)},
             {"parameters", property("object", "With parts: the recipe's parameters.")},
             {"materials", property("object", "With parts: the recipe's materials by name; each "
                                              "is written as a file, or made from the brief's "
                                              "material word.")},
             {"points", std::move(points)},
             {"recipe", text_property("A prop recipe made before (a .model.json): keeps the "
                                      "recipe and existing material or paint files, makes missing "
                                      "ones from the brief and seed it recorded, and rebuilds the "
                                      "rest. name and out default to its own.")},
             {"brief", property("string", "What the prop is like, in words.")},
             {"seed", std::move(seed)},
             {"out", text_property("The folder to write to. Default props.")},
             {"save_kind", std::move(save_kind)},
             {"variants", std::move(variants)},
             {"export", std::move(exported)}},
            {}),
        .handler = prop_generate,
    });
}

} // namespace slash::command

#include <chrono>

void slash::command::timing_tick(const char* step, const std::string& what) {
    static const auto start = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    slash::log::info("TIMING", {{"step", std::string(step)}, {"what", what},
                                {"ms", static_cast<double>(ms)}});
}
