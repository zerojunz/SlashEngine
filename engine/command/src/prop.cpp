#include "slash/command/prop.hpp"

#include "character_look.hpp"
#include "params.hpp"
#include "staging.hpp"
#include "values.hpp"

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/prop.hpp"
#include "slash/storyboard/storyboard.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// prop.generate: a prop's model recipe, and a .standard_material.json file for each of its
// materials, made from a kind of prop, from parts, or from a recipe it made before. Built with
// -ffp-contract=off, so the collision box and the palette colors are the same everywhere.
namespace slash::command {
using namespace character;
namespace {

constexpr std::string_view kRecipeSuffix = ".model.json";
constexpr std::string_view kMaterialSuffix = ".standard_material.json";
constexpr std::string_view kKindFolder = "props/kinds/";
constexpr std::string_view kDefaultOut = "props";
constexpr std::string_view kCollisionPart = "collision-convcolonly";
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
                return make_error(ErrorCode::InvalidArgument, path + kind.error().message);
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

    [[nodiscard]] Reply operator()(std::string_view at, const std::string& message) const {
        const std::string prefixed =
            (at.empty() ? std::string() : std::string(at) + ": ") + message;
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

// The word a slot is made of: the brief's, else the kind's.
std::optional<std::string> word_for(const scene3d::PropWish& wish, const json::Value* kind_slots,
                                    const std::string& slot) {
    if (const auto given = wish.slot_materials.find(slot); given != wish.slot_materials.end()) {
        return given->second;
    }
    if (kind_slots != nullptr) {
        if (const json::Value* word = kind_slots->find(slot);
            word != nullptr && word->is_string()) {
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
    // A material no slot names stays in the recipe as the kind wrote it.
    for (const std::string& slot : keys_of(made.doc.find("materials"))) {
        if (const auto word = word_for(made.wish, slots, slot)) {
            make_slot(made.materials, plan.prefix + plan.stem + "_", slot, *word,
                      plan.board.palette, plan.seed);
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
            // A material as given is written as a file of its own.
            json::Value file = given;
            file["format"] = 1;
            const std::string path = material_path(prefix, slot);
            made.materials.files[slot] = {path, json::write(file)};
            made.materials.refs[slot] = path;
            made.materials.words[slot] = "painted";
            made.doc["materials"][slot] = path;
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
        if (auto found = find_kind(session, kind_name); found) {
            kind = std::move(found).value();
            made.kind = kind;
            known = true;
        }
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
        const auto word = word_for(made.wish, kind_slots, slot);
        if (word) {
            make_slot(made.materials, prefix, slot, *word, plan.board.palette, plan.seed);
            continue;
        }
        // A material the brief and the kind don't name keeps the file it has, or is plain
        // painted when that is gone.
        auto text = session.read_project_file(path);
        if (!text) {
            failed = param_error(text.error(), "/recipe");
            return std::nullopt;
        }
        if (const std::optional<std::string>& contents = text.value(); contents) {
            made.materials.files[slot] = {path, *contents};
            made.materials.refs[slot] = path;
            made.materials.words[slot] = "painted";
        } else {
            make_slot(made.materials, prefix, slot, "painted", plan.board.palette, plan.seed);
        }
    }
    return made;
}

// The saved kind's ranges: each numeric parameter a quarter either way.
json::Value ranges_around(const json::Value* parameters) {
    json::Value ranges = json::Object{};
    if (parameters != nullptr && parameters->is_object()) {
        for (const auto& [name, value] : parameters->as_object()) {
            if (!value.is_number()) {
                continue;
            }
            const double v = value.as_double();
            const double low = std::min(v * (1.0 - kRangeShare), v * (1.0 + kRangeShare));
            const double high = std::max(v * (1.0 - kRangeShare), v * (1.0 + kRangeShare));
            ranges[name] = json::Array{number_value(low), number_value(high)};
        }
    }
    return ranges;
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
        const json::Value* word = words->find(phrase);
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
            kept[phrase] = std::move(copy);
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
        std::string chosen = word != made.materials.words.end() ? word->second : "painted";
        if (word == made.materials.words.end() && made.kind) {
            if (const auto given = word_for(made.wish, slots_of(*made.kind), slot)) {
                chosen = *given;
            }
        }
        slot_words[slot] = chosen;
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
    prop["ranges"] = ranges_around(out.find("parameters"));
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

Reply prop_generate(Session& session, const json::Value& params) {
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
    const Pointer pointer{plan.source, given_parts};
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
    if (most && static_cast<std::int64_t>(summary.triangles) > *most) {
        return pointer("", "builds " + std::to_string(summary.triangles) + " triangles, over the " +
                               std::to_string(*most) + " that " + budget_by + " allows");
    }

    // Every file's bytes, before any is staged.
    std::vector<std::pair<std::string, std::string>> output;
    output.emplace_back(plan.recipe_path,
                        plan.source == Source::Recipe ? saved_text : json::write(made->doc));
    for (const auto& [slot, file] : made->materials.files) {
        output.emplace_back(file.path, file.bytes);
    }
    if (const json::Value* save = params.find("save_kind"); save != nullptr) {
        auto kind =
            saved_kind(save->as_string(), *made, made->doc, summary.triangles, plan.board, read);
        if (!kind) {
            return param_error(kind.error(), "/save_kind");
        }
        output.emplace_back(std::string(kKindFolder) + save->as_string() +
                                std::string(kRecipeSuffix),
                            json::write(kind.value()));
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
    json::Value exported = property("array", "What to write: recipe (the .model.json and its "
                                             "material files). Default [\"recipe\"].");
    exported["items"] = json::Object{{"type", "string"}, {"enum", json::Array{"recipe"}}};
    exported["minItems"] = 1;
    registry.add({
        .name = "prop.generate",
        .description =
            "Makes a prop: a .model.json recipe and a .standard_material.json file for each of "
            "its materials. Give one of kind (a built-in one such as crate or lamp_post, or a "
            "saved props/kinds/<kind>.model.json), parts (recipe parts you write, with a "
            "collision box fit to them) or recipe (a prop made before, to make its material "
            "files again). A brief (\"a tall weathered oak crate with iron bands\") moves a "
            "kind's parameters and materials; the same kind, brief and seed make the same "
            "bytes. Returns the files, what the brief understood and ignored, size and "
            "triangles.",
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
             {"recipe", text_property("A prop recipe made before (a .model.json): its files are "
                                      "made again from the brief and seed it recorded; the "
                                      "recipe itself stays. name and out default to its own.")},
             {"brief", property("string", "What the prop is like, in words.")},
             {"seed", std::move(seed)},
             {"out", text_property("The folder to write to. Default props.")},
             {"save_kind", std::move(save_kind)},
             {"export", std::move(exported)}},
            {}),
        .handler = prop_generate,
    });
}

} // namespace slash::command
