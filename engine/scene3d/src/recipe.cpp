#include "slash/scene3d/recipe.hpp"

#include "model_internal.hpp"
#include "small_helpers.hpp"
#include "world_access.hpp"

#include "slash/core/expression.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/csg.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/serialize.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <manifold/manifold.h>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

// The most copies an array makes, and the most shapes a recipe makes in all.
constexpr std::int64_t kMaxCopies = 1024;
constexpr std::size_t kMaxShapes = 4096;
constexpr float kPi = std::numbers::pi_v<float>;

using detail::builtin_components;

// ---- Fields ----

enum class Kind : std::uint8_t { Number, Integer, Boolean, Vector, Polygon, Choice, Path };

struct Field {
    std::string_view name;
    Kind kind;
    std::string_view doc;
    // The component whose field of the same name gives its limits and default, or "".
    std::string_view component;
    std::vector<std::string_view> choices{}; // NOLINT(readability-redundant-member-init)
};

// The fields a part's shape takes, beyond those every part has.
const std::vector<Field>& shape_fields() {
    static const std::vector<Field> fields{
        {"size", Kind::Vector, "box and prism: width, height and depth in meters, as [x, y, z].",
         "SolidBox3D"},
        {"radius", Kind::Number, "sphere, cylinder and capsule: meters.", "SolidSphere3D"},
        {"height", Kind::Number, "cylinder and capsule: meters along y, end to end.",
         "SolidCylinder3D"},
        {"radial_segments", Kind::Integer,
         "sphere and capsule: corners around y; 12 for a sphere, 64 for a capsule.",
         "SolidSphere3D"},
        {"rings", Kind::Integer,
         "sphere and capsule: rows of corners from top to bottom; 6 for a sphere, 8 for a capsule.",
         "SolidSphere3D"},
        {"sides", Kind::Integer, "cylinder and torus: corners around y.", "SolidCylinder3D"},
        {"cone", Kind::Boolean, "cylinder: a cone with its point up.", "SolidCylinder3D"},
        {"inner_radius", Kind::Number, "torus: meters from y to the ring's inside.",
         "SolidTorus3D"},
        {"outer_radius", Kind::Number, "torus: meters from y to the ring's outside.",
         "SolidTorus3D"},
        {"ring_sides", Kind::Integer, "torus: corners around the ring.", "SolidTorus3D"},
        {"smooth_faces", Kind::Boolean,
         "sphere, cylinder, torus and polygon: shade across faces as one smooth surface; on but "
         "for a polygon.",
         "SolidSphere3D"},
        {"polygon", Kind::Polygon,
         "polygon: at least 3 points [x, y] in the part's xy plane, in meters.",
         "SolidExtrusion3D"},
        {"mode", Kind::Choice,
         "polygon: pushed depth along -z (\"depth\"), spun around y (\"spin\", a lathe) or swept "
         "along path (\"path\").",
         "SolidExtrusion3D", std::vector<std::string_view>{"depth", "spin", "path"}},
        {"depth", Kind::Number, "polygon, depth mode: meters along -z.", "SolidExtrusion3D"},
        {"spin_degrees", Kind::Number, "polygon, spin mode: degrees around y.", "SolidExtrusion3D"},
        {"spin_sides", Kind::Integer, "polygon, spin mode: steps around y.", "SolidExtrusion3D"},
        {"path", Kind::Path,
         "polygon, path mode: the curve it is swept along, as a Spline3D's fields, in the part's "
         "space.",
         ""},
        {"path_interval_type", Kind::Choice,
         "polygon, path mode: path_interval is \"distance\" in meters or \"subdivide\" each "
         "curve segment.",
         "SolidExtrusion3D", std::vector<std::string_view>{"distance", "subdivide"}},
        {"path_interval", Kind::Number, "polygon, path mode: how often a ring is placed.",
         "SolidExtrusion3D"},
        {"path_simplify_angle", Kind::Number,
         "polygon, path mode: degrees of bend under which rings are left out.", "SolidExtrusion3D"},
        {"path_rotation", Kind::Choice, "polygon, path mode: how the polygon turns along the path.",
         "SolidExtrusion3D", std::vector<std::string_view>{"polygon", "path", "path_follow"}},
        {"path_rotation_accurate", Kind::Boolean,
         "polygon, path mode: turn by the curve's exact direction.", "SolidExtrusion3D"},
        {"path_continuous_u", Kind::Boolean,
         "polygon, path mode: texture coordinates run on along the path.", "SolidExtrusion3D"},
        {"path_u_distance", Kind::Number,
         "polygon, path mode: meters along the path a texture spans.", "SolidExtrusion3D"},
        {"path_joined", Kind::Boolean, "polygon, path mode: join the path's ends.",
         "SolidExtrusion3D"},
        {"left_to_right", Kind::Number, "prism: where its top edge is, 0 left to 1 right.",
         "PrismGeometry"},
        {"subdivide_width", Kind::Integer, "prism: cuts across x.", "PrismGeometry"},
        {"subdivide_height", Kind::Integer, "prism: cuts across y.", "PrismGeometry"},
        {"subdivide_depth", Kind::Integer, "prism: cuts across z.", "PrismGeometry"},
        {"bevel", Kind::Number,
         "box and cylinder: meters its edges are rounded by; 0 leaves them sharp.", ""},
        {"bevel_segments", Kind::Integer,
         "box and cylinder: steps round each bevel; 1 cuts edges flat (a chamfer).", ""},
    };
    return fields;
}

const Field* find_field(std::string_view name) {
    const auto& fields = shape_fields();
    const auto found =
        std::ranges::find_if(fields, [&](const Field& field) { return field.name == name; });
    return found == fields.end() ? nullptr : &*found;
}

// Each shape and the fields it takes.
struct ShapeKind {
    std::string_view name;
    std::vector<std::string_view> fields;
};

const std::vector<ShapeKind>& shape_kinds() {
    static const std::vector<ShapeKind> kinds{
        {"combiner", {}},
        {"box", {"size", "bevel", "bevel_segments"}},
        {"sphere", {"radius", "radial_segments", "rings", "smooth_faces"}},
        {"cylinder",
         {"radius", "height", "sides", "cone", "smooth_faces", "bevel", "bevel_segments"}},
        {"torus", {"inner_radius", "outer_radius", "sides", "ring_sides", "smooth_faces"}},
        {"polygon",
         {"polygon", "mode", "depth", "spin_degrees", "spin_sides", "path", "path_interval_type",
          "path_interval", "path_simplify_angle", "path_rotation", "path_rotation_accurate",
          "path_continuous_u", "path_u_distance", "path_joined", "smooth_faces"}},
        {"capsule", {"radius", "height", "radial_segments", "rings"}},
        {"prism",
         {"left_to_right", "size", "subdivide_width", "subdivide_height", "subdivide_depth"}},
    };
    return kinds;
}

const ShapeKind& shape_kind(std::string_view name) {
    const auto& kinds = shape_kinds();
    const auto found =
        std::ranges::find_if(kinds, [&](const ShapeKind& kind) { return kind.name == name; });
    return found == kinds.end() ? kinds.front() : *found;
}

// ---- Schema ----

// The limits a component gives its field of the same name.
json::Value component_limits(std::string_view component, std::string_view field) {
    json::Value out;
    if (component.empty()) {
        return out;
    }
    world::SchemaBuilder builder;
    (void)builtin_components().find(component)->schema(builder);
    const json::Value* properties = nullptr;
    if (const auto found = builder.definitions().find(component);
        found != builder.definitions().end()) {
        properties = found->second.find("properties");
    }
    const json::Value* property = properties != nullptr ? properties->find(field) : nullptr;
    if (property == nullptr) {
        return out;
    }
    for (const std::string_view key : {"minimum", "maximum", "default"}) {
        if (const json::Value* value = property->find(key); value != nullptr) {
            out[key] = *value;
        }
    }
    return out;
}

// A number, or with loose an expression in its place.
json::Value number_schema(std::string_view type, std::string_view doc, bool loose,
                          const json::Value& limits = {}) {
    json::Value number;
    number["type"] = type;
    if (limits.is_object()) {
        for (const auto& [key, value] : limits.as_object()) {
            if (key != "default") {
                number[key] = value;
            }
        }
    }
    json::Value out;
    if (loose) {
        json::Value expression;
        expression["$ref"] = "#/$defs/Expression";
        out["anyOf"] = json::Array{std::move(number), std::move(expression)};
    } else {
        out = std::move(number);
    }
    if (!doc.empty()) {
        out["description"] = doc;
    }
    if (const json::Value* fallback = limits.is_object() ? limits.find("default") : nullptr;
        fallback != nullptr) {
        out["default"] = *fallback;
    }
    return out;
}

json::Value vector_schema(std::size_t count, std::string_view doc, bool loose) {
    json::Value out;
    out["type"] = "array";
    out["minItems"] = static_cast<std::int64_t>(count);
    out["maxItems"] = static_cast<std::int64_t>(count);
    out["items"] = number_schema("number", "", loose);
    out["description"] = doc;
    return out;
}

json::Value choice_schema(const std::vector<std::string_view>& choices, std::string_view doc,
                          std::string_view fallback) {
    json::Value out;
    out["type"] = "string";
    json::Array values;
    for (const std::string_view choice : choices) {
        values.emplace_back(std::string(choice));
    }
    out["enum"] = std::move(values);
    out["default"] = fallback;
    out["description"] = doc;
    return out;
}

json::Value field_schema(const Field& field, bool loose, world::SchemaBuilder& builder) {
    json::Value limits = component_limits(field.component, field.name);
    // Shapes differ in these defaults, which the fields' docs give.
    if (limits.is_object() && (field.name == "radial_segments" || field.name == "rings" ||
                               field.name == "smooth_faces")) {
        limits.as_object().erase("default");
    }
    switch (field.kind) {
    case Kind::Number:
        return number_schema("number", field.doc, loose, limits);
    case Kind::Integer: {
        json::Value bounded = limits.is_object() ? limits : json::Value(json::Object{});
        if (field.name == "bevel_segments") {
            bounded["minimum"] = 1;
            bounded["maximum"] = 16;
            bounded["default"] = 4;
        }
        return number_schema("integer", field.doc, loose, bounded);
    }
    case Kind::Boolean:
        return number_schema("boolean", field.doc, loose, limits);
    case Kind::Vector:
        return vector_schema(3, field.doc, loose);
    case Kind::Polygon: {
        json::Value out;
        out["type"] = "array";
        out["items"] = vector_schema(2, "[x, y] in meters.", loose);
        out["description"] = field.doc;
        return out;
    }
    case Kind::Choice: {
        const json::Value* fallback = limits.find("default");
        return choice_schema(field.choices, field.doc,
                             fallback != nullptr ? fallback->as_string() : field.choices.front());
    }
    case Kind::Path: {
        json::Value out = builtin_components().find("Spline3D")->schema(builder);
        out["description"] = field.doc;
        return out;
    }
    }
    return {};
}

void transform_properties(json::Value& properties, bool loose) {
    properties["position"] = vector_schema(3, "Meters, as [x, y, z].", loose);
    properties["rotation"] =
        vector_schema(3, "Radians about each axis, as Transform3D's (YXZ order).", loose);
    properties["scale"] = vector_schema(3, "As [x, y, z].", loose);
}

// The "prop" block of a prop kind or of a recipe a kind made (prop.hpp). Building ignores it.
json::Value prop_schema() {
    const auto text = [](std::string_view doc) {
        json::Value out;
        out["type"] = "string";
        out["minLength"] = 1;
        out["description"] = std::string(doc);
        return out;
    };
    const auto names = [&text](std::string_view doc) {
        json::Value out;
        out["type"] = "array";
        out["items"] = text("A part's name.");
        out["description"] = std::string(doc);
        return out;
    };
    json::Value prop;
    prop["type"] = "object";
    prop["additionalProperties"] = false;
    prop["description"] =
        "A prop kind's words and ranges, or in a recipe prop.generate made, the kind, seed and "
        "brief it came from. Building the model ignores it.";
    json::Value& properties = prop["properties"];
    properties["kind"] = text("A recipe a kind made: the kind's name.");
    properties["seed"]["type"] = "integer";
    properties["seed"]["minimum"] = 0;
    properties["seed"]["description"] =
        "A recipe prop.generate made: the seed its parameters and materials came from.";
    properties["brief"] = text("A recipe a kind or parts made: the brief it was read from.");
    properties["group"] = text("A kind: its group, such as containers or furniture.");
    properties["primary"] =
        text("A kind: the slot a material or color word with no slot after it applies to.");
    json::Value range;
    range["type"] = "array";
    range["items"]["type"] = "number";
    range["minItems"] = 2;
    range["maxItems"] = 2;
    range["description"] = "[low, high], in the parameter's own units.";
    properties["ranges"]["type"] = "object";
    properties["ranges"]["additionalProperties"] = std::move(range);
    properties["ranges"]["description"] =
        "A kind: the parameters a brief's words and the seed move, each between low and high.";
    properties["slots"]["type"] = "object";
    properties["slots"]["additionalProperties"] = json::Object{
        {"type", json::Array{"string", "null"}},
        {"description",
         "The material word the slot starts as, or null to keep the recipe's own material."}};
    properties["slots"]["description"] =
        "A kind: its materials, by name in the recipe's materials, with the word each is made of "
        "(or null to keep the recipe's own material).";
    properties["extras"]["type"] = "object";
    properties["extras"]["additionalProperties"]["$ref"] = "#/$defs/Part";
    properties["extras"]["description"] =
        "A kind: top-level parts a word's add puts in, as written under parts.";
    json::Value word;
    word["type"] = "object";
    word["additionalProperties"] = false;
    word["description"] = "What a word in a brief does to the recipe.";
    word["properties"]["lean"]["type"] = "object";
    word["properties"]["lean"]["additionalProperties"] =
        json::Object{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
    word["properties"]["lean"]["description"] =
        "Parameters to put at this fraction of their range, 0 low to 1 high.";
    word["properties"]["add"] = names("Parts of extras to add.");
    word["properties"]["remove"] = names("Top-level parts to take out.");
    word["properties"]["count"] =
        text("A parameter to set to the number written before the word (\"three\" or 3), whole.");
    properties["words"]["type"] = "object";
    properties["words"]["additionalProperties"] = std::move(word);
    properties["words"]["description"] = "A kind: words and phrases a brief may use, such as "
                                         "\"iron bands\", by their lowercase text.";
    return prop;
}

json::Value make_schema(bool loose) {
    json::Value part;
    part["type"] = "object";
    part["additionalProperties"] = false;
    part["description"] = "A shape, combined with the shapes before it under the same parent by "
                          "its operation; or at the top level, a named part of the model.";
    json::Value& properties = part["properties"];
    properties["name"]["type"] = "string";
    properties["name"]["minLength"] = 1;
    properties["name"]["description"] =
        "A top-level part's node name, by which animations and Skeleton3D poses move it.";
    json::Array shapes;
    for (const ShapeKind& kind : shape_kinds()) {
        shapes.emplace_back(std::string(kind.name));
    }
    properties["shape"]["type"] = "string";
    properties["shape"]["enum"] = std::move(shapes);
    properties["shape"]["default"] = "combiner";
    properties["shape"]["description"] =
        "combiner (only its children, as SolidGroup3D), box, sphere, cylinder, torus, polygon "
        "(SolidExtrusion3D), capsule or prism (SolidMesh3D of that primitive mesh).";
    properties["model"]["type"] = "string";
    properties["model"]["minLength"] = 1;
    properties["model"]["description"] =
        "A top-level part only: another model file (a recipe, glTF, OBJ, FBX or .blend) by project "
        "path, its nodes placed under this part's node. It takes only name, position, rotation, "
        "scale and array.";
    properties["operation"] =
        choice_schema({"union", "intersection", "subtraction"},
                      "How it combines with the shapes before it under the same parent.", "union");
    properties["material"]["type"] = "string";
    properties["material"]["description"] =
        "A name in materials, for this shape and the shapes under it that name none; the default "
        "material without.";
    transform_properties(properties, loose);
    properties["flip_faces"] = number_schema("boolean", "Turns its faces inside out.", loose);
    world::SchemaBuilder builder;
    for (const Field& field : shape_fields()) {
        properties[field.name] = field_schema(field, loose, builder);
    }
    json::Value array;
    array["type"] = "object";
    array["additionalProperties"] = false;
    array["required"] = json::Array{"count"};
    array["description"] =
        "Copies of the part: each placed by this step's transform after the one before it, so "
        "position lines them up and rotation turns them round the parent's origin.";
    array["properties"]["count"] =
        number_schema("integer", "How many, the part itself first.", loose,
                      json::Object{{"minimum", 1}, {"maximum", kMaxCopies}});
    transform_properties(array["properties"], loose);
    properties["array"] = std::move(array);
    properties["children"]["type"] = "array";
    properties["children"]["items"]["$ref"] = "#/$defs/Part";
    properties["children"]["description"] =
        "Shapes in its space, combined with it in order, as a CSG shape's children.";

    (void)builtin_components().find("Surface3D")->schema(builder);
    json::Value fields = builder.definition("Surface3D");
    fields["properties"]["extends"]["type"] = "string";
    fields["properties"]["extends"]["minLength"] = 1;
    fields["properties"]["extends"]["description"] =
        "A material file (.standard_material.json) by project path, which the other fields "
        "change.";
    fields = builder.define("Material", std::move(fields));
    json::Value file;
    file["type"] = "string";
    file["minLength"] = 1;
    file["description"] = "A material file (.standard_material.json) by project path, as it is.";
    json::Value material;
    material["anyOf"] = json::Array{std::move(file), std::move(fields)};

    json::Value schema;
    schema["$schema"] = "https://json-schema.org/draft/2020-12/schema";
    schema["title"] = "SlashEngine model recipe";
    schema["description"] =
        "A model as named parameters, materials and parts made of CSG shapes, which the engine "
        "builds when it loads the file.";
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["required"] = json::Array{"format", "parts"};
    schema["properties"]["format"]["const"] = 1;
    schema["properties"]["format"]["description"] = "Format version. Must be 1.";
    json::Value parameter;
    parameter["description"] = "A number, or an expression over the other parameters.";
    parameter["anyOf"] =
        json::Array{json::Object{{"type", "number"}}, json::Object{{"$ref", "#/$defs/Expression"}}};
    schema["properties"]["parameters"]["type"] = "object";
    schema["properties"]["parameters"]["description"] =
        "Numbers by name (letters, digits and '_', not starting with a digit), which parts' "
        "expressions read.";
    // Form names go in paths after "::", so they keep to letters, digits, '_' and '-'.
    constexpr std::string_view kFormName = "^[A-Za-z0-9_-]+$";
    json::Value form;
    form["type"] = "object";
    form["additionalProperties"] = false;
    form["properties"]["parameters"]["type"] = "object";
    form["properties"]["parameters"]["description"] = "New values for the recipe's parameters.";
    form["properties"]["parameters"]["additionalProperties"] = parameter;
    form["properties"]["materials"]["type"] = "object";
    form["properties"]["materials"]["description"] =
        "Surface3D fields by material name, over the recipe's, or new materials; a "
        "material file's path replaces the material.";
    form["properties"]["materials"]["additionalProperties"] = material;
    json::Value changed_part;
    changed_part["anyOf"] =
        json::Array{json::Object{{"type", "null"}}, json::Object{{"$ref", "#/$defs/Part"}}};
    form["properties"]["parts"]["type"] = "object";
    form["properties"]["parts"]["description"] =
        "Fields over the parts of that name, top-level or not, or null to leave them out.";
    form["properties"]["parts"]["additionalProperties"] = std::move(changed_part);
    form["properties"]["checks"] = model_checks_schema();
    form["properties"]["checks"]["description"] =
        "Checks over the recipe's, field by field, for what the form changes.";
    schema["properties"]["parameters"]["additionalProperties"] = std::move(parameter);
    schema["properties"]["materials"]["type"] = "object";
    schema["properties"]["materials"]["description"] =
        "Materials by name, which parts' material names: Surface3D fields, a material "
        "file's path, or fields with extends naming the file they change.";
    schema["properties"]["materials"]["additionalProperties"] = std::move(material);
    schema["properties"]["parts"]["type"] = "array";
    schema["properties"]["parts"]["minItems"] = 1;
    schema["properties"]["parts"]["items"]["$ref"] = "#/$defs/Part";
    schema["properties"]["parts"]["description"] =
        "The model's parts: each a node of its own, drawn as one mesh.";
    json::Value point;
    point["type"] = "object";
    point["additionalProperties"] = false;
    point["required"] = json::Array{"name"};
    point["description"] =
        "An attachment point: a node with no mesh, which a BoneSocket3D's bone_name follows.";
    point["properties"]["name"]["type"] = "string";
    point["properties"]["name"]["minLength"] = 1;
    point["properties"]["name"]["description"] = "Its node name, unique in the model.";
    point["properties"]["part"]["type"] = "string";
    point["properties"]["part"]["minLength"] = 1;
    point["properties"]["part"]["description"] =
        "A top-level part's node name (a copy's numbered one), to place it in and move with. "
        "Default: the model's origin.";
    point["properties"]["position"] = vector_schema(3, "Meters, as [x, y, z].", loose);
    point["properties"]["rotation"] =
        vector_schema(3, "Radians about each axis, as Transform3D's (YXZ order).", loose);
    schema["properties"]["points"]["type"] = "array";
    schema["properties"]["points"]["items"] = std::move(point);
    schema["properties"]["points"]["description"] =
        "Named places on the model where other things attach: a seat, a muzzle, a door's handle.";
    schema["properties"]["checks"] = model_checks_schema();
    schema["properties"]["prop"] = prop_schema();
    form["description"] = "The recipe's parameters, materials and parts as this form changes them.";
    schema["properties"][std::string(kVariants)]["type"] = "object";
    schema["properties"][std::string(kVariants)]["description"] =
        "Named options of the model, such as \"damaged\" or \"winter\", which a model path picks "
        "after \"::\" (\"props/crate.model.json::damaged\").";
    schema["properties"][std::string(kVariants)]["additionalProperties"] = form;
    schema["properties"][std::string(kVariants)]["propertyNames"]["pattern"] = kFormName;
    schema["properties"][std::string(kQuality)]["type"] = "object";
    schema["properties"][std::string(kQuality)]["description"] =
        "Quality tiers, such as \"phone\", which an export preset's model_quality applies to the "
        "recipe and its variants.";
    schema["properties"][std::string(kQuality)]["additionalProperties"] = std::move(form);
    schema["properties"][std::string(kQuality)]["propertyNames"]["pattern"] = kFormName;
    json::Value definitions = builder.definitions();
    definitions["Part"] = std::move(part);
    json::Value expression;
    expression["type"] = "string";
    expression["description"] = "\"=\" then an expression over the parameters, such as \"=width / "
                                "2 - 0.05\"; its value takes the string's place.";
    definitions["Expression"] = std::move(expression);
    schema["$defs"] = std::move(definitions);
    return schema;
}

// ---- Expressions ----

bool is_expression(const json::Value& value) {
    return value.is_string() && value.as_string().starts_with('=');
}

bool is_identifier(std::string_view name) {
    if (name.empty() || (name.front() >= '0' && name.front() <= '9')) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_';
    });
}

// Works out every parameter and every expression in the parts, in place, reporting each
// failure at its pointer and leaving 0 where it was.
class Evaluator {
public:
    Evaluator(json::Value& doc, std::vector<json::ValidationError>& errors)
        : doc_(doc), errors_(errors) {}

    void run() {
        if (json::Value* parameters = doc_.find("parameters");
            parameters != nullptr && parameters->is_object()) {
            for (const auto& [name, value] : parameters->as_object()) {
                names_.push_back(name);
                if (!is_identifier(name) || kReserved.contains(name)) {
                    errors_.push_back(
                        {"/parameters/" + json::pointer_escape(name),
                         "isn't a parameter name: use letters, digits and '_', not starting with "
                         "a digit, and none of PI, TAU, INF, NAN, true, false, null, and, or and "
                         "not"});
                }
            }
            for (const std::string& name : names_) {
                (void)parameter(name);
            }
            for (const std::string& name : names_) {
                const auto found = values_.find(name);
                (*parameters)[name] =
                    found != values_.end() && found->second ? *found->second : json::Value(0.0);
            }
        }
        if (json::Value* parts = doc_.find("parts"); parts != nullptr) {
            walk(*parts, "/parts");
        }
        if (json::Value* points = doc_.find("points"); points != nullptr) {
            walk(*points, "/points");
        }
    }

private:
    static inline const std::set<std::string, std::less<>> kReserved = {
        "PI", "TAU", "INF", "NAN", "true", "false", "null", "and", "or", "not"};

    // A parameter's value, working it out the first time; nullopt when it fails.
    std::optional<json::Value> parameter(const std::string& name) {
        if (const auto found = values_.find(name); found != values_.end()) {
            return found->second;
        }
        const std::string at = "/parameters/" + json::pointer_escape(name);
        if (std::ranges::find(stack_, name) != stack_.end()) {
            std::string chain;
            for (const std::string& step : stack_) {
                chain += step + " -> ";
            }
            errors_.push_back({at, "depends on itself: " + chain + name});
            values_[name] = std::nullopt;
            return std::nullopt;
        }
        const json::Value& value = doc_.find("parameters")->as_object().at(name);
        std::optional<json::Value> out;
        if (value.is_number()) {
            out = json::Value(value.as_double());
        } else if (is_expression(value)) {
            stack_.push_back(name);
            out = evaluate(value.as_string(), at);
            stack_.pop_back();
        } else {
            errors_.push_back({at, "expected a number or an expression starting with '='"});
        }
        values_[name] = out;
        return out;
    }

    std::optional<json::Value> evaluate(const std::string& text, const std::string& at) {
        auto parsed = Expression::parse(std::string_view(text).substr(1));
        if (!parsed) {
            errors_.push_back({at, "expression " + quoted(text) + ": " + parsed.error().message});
            return std::nullopt;
        }
        bool failed = false;
        for (const std::string& name : parsed.value().names()) {
            if (std::ranges::find(names_, name) != names_.end()) {
                if (!parameter(name)) {
                    failed = true;
                }
                continue;
            }
            std::string message = "expression " + quoted(text) + " reads " + quoted(name) +
                                  ", which isn't a parameter";
            if (const std::string_view near = closest_match(name, names_); !near.empty()) {
                message += " (did you mean " + quoted(near) + "?)";
            }
            errors_.push_back({at, std::move(message)});
            failed = true;
        }
        if (failed) {
            return std::nullopt;
        }
        auto result =
            parsed.value().execute([&](std::string_view name) -> std::optional<json::Value> {
                const auto found = values_.find(name);
                if (found == values_.end()) {
                    return std::nullopt;
                }
                return found->second;
            });
        if (!result) {
            errors_.push_back({at, "expression " + quoted(text) + ": " + result.error().message});
            return std::nullopt;
        }
        if (!result.value().is_number() && !result.value().is_bool()) {
            errors_.push_back(
                {at, "expression " + quoted(text) +
                         " gives neither a number nor a boolean: " + json::write(result.value())});
            return std::nullopt;
        }
        if (result.value().is_number() && !std::isfinite(result.value().as_double())) {
            errors_.push_back({at, "expression " + quoted(text) + " gives " +
                                       json::write(result.value()) + ", not a finite number"});
            return std::nullopt;
        }
        return std::move(result).value();
    }

    void walk(json::Value& value, const std::string& at) {
        if (is_expression(value)) {
            std::optional<json::Value> result = evaluate(value.as_string(), at);
            value = result ? std::move(*result) : json::Value(0.0);
        } else if (value.is_array()) {
            json::Array& items = value.as_array();
            for (std::size_t i = 0; i < items.size(); ++i) {
                walk(items[i], at + "/" + std::to_string(i));
            }
        } else if (value.is_object()) {
            for (auto& [key, item] : value.as_object()) {
                walk(item, at + "/" + json::pointer_escape(key));
            }
        }
    }

    json::Value& doc_;
    std::vector<json::ValidationError>& errors_;
    std::vector<std::string> names_;
    std::map<std::string, std::optional<json::Value>, std::less<>> values_;
    std::vector<std::string> stack_;
};

// ---- Bevels ----

using detail::normalized_or_zero;

Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

// Planar texture coordinates in meters, across the axis a face mostly faces.
std::array<float, 2> planar_uv(Vec3 p, Vec3 n) {
    const float ax = std::abs(n.x);
    const float ay = std::abs(n.y);
    const float az = std::abs(n.z);
    if (ax >= ay && ax >= az) {
        return {static_cast<float>(p.z), static_cast<float>(-p.y)};
    }
    if (ay >= az) {
        return {static_cast<float>(p.x), static_cast<float>(p.z)};
    }
    return {static_cast<float>(p.x), static_cast<float>(-p.y)};
}

// The convex hull of points as a model of one surface in clockwise winding, each corner's normal
// pointing away from the nearest point of the shape inside (inner), or with flat each face's.
std::shared_ptr<const Model> hull_model(const std::vector<Vec3>& points,
                                        const std::function<Vec3(Vec3)>& inner, bool flat) {
    std::vector<manifold::vec3> corners;
    corners.reserve(points.size());
    for (const Vec3 p : points) {
        corners.emplace_back(p.x, p.y, p.z);
    }
    const manifold::MeshGL mesh = manifold::Manifold::Hull(corners).GetMeshGL();
    const std::size_t stride = mesh.numProp;
    const auto at = [&](std::uint32_t index) {
        const std::size_t base = static_cast<std::size_t>(index) * stride;
        return Vec3{mesh.vertProperties[base], mesh.vertProperties[base + 1],
                    mesh.vertProperties[base + 2]};
    };
    ModelSurface surface;
    const auto vertex = [](Vec3 p, Vec3 n) {
        render::Vertex3D v;
        v.position = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
        v.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
        v.uv = planar_uv(p, n);
        return v;
    };
    if (!flat) {
        for (std::size_t i = 0; i < mesh.vertProperties.size() / stride; ++i) {
            const Vec3 p = at(static_cast<std::uint32_t>(i));
            surface.vertices.push_back(vertex(p, normalized_or_zero(p - inner(p))));
        }
    }
    for (std::size_t t = 0; t + 2 < mesh.triVerts.size(); t += 3) {
        // Manifold's faces are counter-clockwise from outside; ours are clockwise.
        const std::array<std::uint32_t, 3> corner{mesh.triVerts[t], mesh.triVerts[t + 2],
                                                  mesh.triVerts[t + 1]};
        if (!flat) {
            surface.indices.insert(surface.indices.end(), corner.begin(), corner.end());
            continue;
        }
        const Vec3 a = at(corner[0]);
        const Vec3 b = at(corner[1]);
        const Vec3 c = at(corner[2]);
        const Vec3 n = normalized_or_zero(cross(c - a, b - a));
        for (const Vec3 p : {a, b, c}) {
            surface.indices.push_back(static_cast<std::uint32_t>(surface.vertices.size()));
            surface.vertices.push_back(vertex(p, n));
        }
    }
    auto model = std::make_shared<Model>();
    model->meshes.push_back({.name = "bevel",
                             .surfaces = {std::move(surface)},
                             .blend_shapes = {},
                             .blend_weights = {}});
    model->parts.push_back({.node = "bevel", .mesh = 0, .transform = {}});
    return model;
}

// A box of size with its edges rounded by radius in segments steps: the hull of an eighth of a
// sphere at each corner.
std::shared_ptr<const Model> beveled_box(Vec3 size, float radius, int segments) {
    const Vec3 half{(size.x * 0.5F) - radius, (size.y * 0.5F) - radius, (size.z * 0.5F) - radius};
    std::vector<Vec3> points;
    for (int i = 0; i <= segments; ++i) {
        for (int j = 0; i + j <= segments; ++j) {
            const int k = segments - i - j;
            const Vec3 d = normalized_or_zero(
                {static_cast<float>(i), static_cast<float>(j), static_cast<float>(k)});
            for (const float sx : {-1.0F, 1.0F}) {
                for (const float sy : {-1.0F, 1.0F}) {
                    for (const float sz : {-1.0F, 1.0F}) {
                        points.push_back({sx * (half.x + (d.x * radius)),
                                          sy * (half.y + (d.y * radius)),
                                          sz * (half.z + (d.z * radius))});
                    }
                }
            }
        }
    }
    const auto inner = [half](Vec3 p) {
        return Vec3{std::clamp(p.x, -half.x, half.x), std::clamp(p.y, -half.y, half.y),
                    std::clamp(p.z, -half.z, half.z)};
    };
    return hull_model(points, inner, segments == 1);
}

// A cylinder of radius and height with its rims rounded by bevel in segments steps.
std::shared_ptr<const Model> beveled_cylinder(float radius, float height, int sides, float bevel,
                                              int segments, bool smooth) {
    const float core = radius - bevel;
    const float half = (height * 0.5F) - bevel;
    std::vector<Vec3> points;
    for (int s = 0; s < sides; ++s) {
        const Vec2 around = cos_sin(static_cast<float>(s) * 2.0F * kPi / static_cast<float>(sides));
        for (int t = 0; t <= segments; ++t) {
            const Vec2 arc =
                cos_sin(static_cast<float>(t) * 0.5F * kPi / static_cast<float>(segments));
            const float out = core + (bevel * arc.y);
            const float up = half + (bevel * arc.x);
            points.push_back({around.y * out, up, around.x * out});
            points.push_back({around.y * out, -up, around.x * out});
        }
    }
    const auto inner = [core, half](Vec3 p) {
        const float out = std::sqrt((p.x * p.x) + (p.z * p.z));
        const float scale = out > core && out > 0.0F ? core / out : 1.0F;
        return Vec3{p.x * scale, std::clamp<real_t>(p.y, -half, half), p.z * scale};
    };
    return hull_model(points, inner, segments == 1 || !smooth);
}

// ---- Reading parts ----

world::Affine3D transform_of(const json::Value& object) {
    world::Transform3D transform;
    const auto vec = [](const json::Value& xyz) {
        const json::Array& v = xyz.as_array();
        return Vec3{static_cast<float>(v.at(0).as_double()),
                    static_cast<float>(v.at(1).as_double()),
                    static_cast<float>(v.at(2).as_double())};
    };
    if (const json::Value* position = object.find("position"); position != nullptr) {
        transform.position = vec(*position);
    }
    if (const json::Value* rotation = object.find("rotation"); rotation != nullptr) {
        transform.rotation = vec(*rotation);
    }
    if (const json::Value* scale = object.find("scale"); scale != nullptr) {
        transform.scale = vec(*scale);
    }
    return world::affine(transform);
}

float number_of(const json::Value& object, std::string_view field, float fallback) {
    const json::Value* value = object.find(field);
    return value != nullptr ? static_cast<float>(value->as_double()) : fallback;
}

// A copy of a top-level part: its name, where it is and its shapes.
struct Root {
    std::string name;
    world::Affine3D place;
    CsgTree tree;
    std::string model; // a model part's file, whose nodes go under its node
    std::string at;    // its part's JSON Pointer
};

class Reader {
public:
    explicit Reader(std::vector<json::ValidationError>& errors) : errors_(errors) {}

    void read_materials(const json::Value& doc) {
        const json::Value* materials = doc.find("materials");
        if (materials == nullptr) {
            return;
        }
        for (const auto& [name, fields] : materials->as_object()) {
            world::Surface3D standard;
            std::string path;
            if (auto read = world::from_json(scratch_, fields, standard, path); !read) {
                errors_.push_back(
                    {"/materials/" + json::pointer_escape(name) + path, read.error().message});
                continue;
            }
            materials_.emplace(name, std::move(standard));
        }
    }

    // The copies a part makes, each with its shapes.
    std::vector<CsgTree> read_part(const json::Value& part, const std::string& at,
                                   const std::optional<world::Surface3D>& inherited) {
        std::vector<CsgTree> out;
        if (part.find("model") != nullptr) {
            errors_.push_back({at + "/model", "only a top-level part can be a model; put it in "
                                              "parts and place it there"});
            return out;
        }
        const std::string shape =
            part.find("shape") != nullptr ? part.find("shape")->as_string() : "combiner";
        const ShapeKind& kind = shape_kind(shape);
        bool fits = true;
        for (const auto& [key, value] : part.as_object()) {
            const Field* field = find_field(key);
            if (field == nullptr || std::ranges::find(kind.fields, key) != kind.fields.end()) {
                continue;
            }
            std::string message = "isn't a field of a " + shape;
            if (!kind.fields.empty()) {
                message += ": its fields are";
                for (std::size_t i = 0; i < kind.fields.size(); ++i) {
                    message += (i == 0 ? " " : ", ") + std::string(kind.fields[i]);
                }
            }
            std::string where = at;
            where += '/';
            where += key;
            errors_.push_back({std::move(where), std::move(message)});
            fits = false;
        }
        if (shape == "combiner" && part.find("flip_faces") != nullptr) {
            errors_.push_back({at + "/flip_faces", "a combiner has no faces of its own to flip"});
            fits = false;
        }
        std::optional<world::Surface3D> material = inherited;
        if (const json::Value* name = part.find("material"); name != nullptr) {
            if (const auto found = materials_.find(name->as_string()); found != materials_.end()) {
                material = found->second;
            } else {
                std::string message = quoted(name->as_string()) + " isn't in materials";
                std::vector<std::string_view> names;
                names.reserve(materials_.size());
                for (const auto& entry : materials_) {
                    names.push_back(entry.first);
                }
                if (const std::string_view near = closest_match(name->as_string(), names);
                    !near.empty()) {
                    message += " (did you mean " + quoted(near) + "?)";
                }
                errors_.push_back({at + "/material", std::move(message)});
            }
        }
        std::int64_t count = 1;
        world::Affine3D step;
        if (const json::Value* array = part.find("array"); array != nullptr) {
            count = static_cast<std::int64_t>(array->find("count")->as_double());
            step = transform_of(*array);
        }
        if (!fits) {
            return out;
        }
        std::optional<CsgTree> made = make_shape(part, shape, at, material);
        if (!made) {
            return out;
        }
        if (const json::Value* children = part.find("children"); children != nullptr) {
            const json::Array& list = children->as_array();
            for (std::size_t i = 0; i < list.size(); ++i) {
                std::vector<CsgTree> copies =
                    read_part(list[i], at + "/children/" + std::to_string(i), material);
                made->children.insert(made->children.end(), std::make_move_iterator(copies.begin()),
                                      std::make_move_iterator(copies.end()));
            }
        }
        world::Affine3D place = transform_of(part);
        for (std::int64_t i = 0; i < count; ++i) {
            if (shapes_ >= kMaxShapes) {
                if (!too_many_) {
                    errors_.push_back({at, "makes more than " + std::to_string(kMaxShapes) +
                                               " shapes in all, the most a recipe may"});
                    too_many_ = true;
                }
                break;
            }
            // The first copy's children counted themselves as they were read.
            shapes_ += i == 0 ? 1 : 1 + count_shapes(*made);
            CsgTree copy = *made;
            copy.local = place;
            out.push_back(std::move(copy));
            place = step * place;
        }
        return out;
    }

    [[nodiscard]] const std::map<std::string, world::Surface3D, std::less<>>& materials() const {
        return materials_;
    }

private:
    static std::size_t count_shapes(const CsgTree& tree) {
        std::size_t total = 0;
        for (const CsgTree& child : tree.children) {
            total += 1 + count_shapes(child);
        }
        return total;
    }

    // The part's component, read from its fields as the component's.
    template <typename T>
    std::optional<T> component(const json::Value& part, std::string_view shape,
                               const std::string& at, bool flips = true) {
        json::Value fields = json::Object{};
        for (const std::string_view name : shape_kind(shape).fields) {
            if (name == "bevel" || name == "bevel_segments" || name == "path") {
                continue;
            }
            if (const json::Value* value = part.find(name); value != nullptr) {
                fields[name] = *value;
            }
        }
        if (flips) {
            if (const json::Value* flip = part.find("flip_faces"); flip != nullptr) {
                fields["flip_faces"] = *flip;
            }
        }
        T out;
        std::string path;
        if (auto read = world::from_json(scratch_, fields, out, path); !read) {
            errors_.push_back({at + path, read.error().message});
            return std::nullopt;
        }
        return out;
    }

    // A SolidMesh3D of a primitive mesh or a model.
    static world::SolidMesh3D mesh_shape(const json::Value& part, const std::string& operation) {
        world::SolidMesh3D mesh;
        mesh.operation = operation;
        if (const json::Value* flip = part.find("flip_faces"); flip != nullptr) {
            mesh.flip_faces = flip->as_bool();
        }
        return mesh;
    }

    std::optional<CsgTree> make_shape(const json::Value& part, const std::string& shape,
                                      const std::string& at,
                                      const std::optional<world::Surface3D>& material) {
        const std::string operation =
            part.find("operation") != nullptr ? part.find("operation")->as_string() : "union";
        CsgTree tree;
        tree.where = at;
        tree.material = material;
        const float bevel = number_of(part, "bevel", 0.0F);
        const int segments = static_cast<int>(number_of(part, "bevel_segments", 4.0F));
        if (shape == "combiner") {
            world::SolidGroup3D combiner;
            combiner.operation = operation;
            tree.shape = combiner;
        } else if (shape == "box") {
            auto box = component<world::SolidBox3D>(part, shape, at);
            if (!box) {
                return std::nullopt;
            }
            box->operation = operation;
            const float smallest = std::min({box->size.x, box->size.y, box->size.z});
            if (bevel > 0.0F && bevel * 2.0F > smallest) {
                errors_.push_back({at + "/bevel", "is more than half the box's smallest side (" +
                                                      json::write(json::Value(smallest)) +
                                                      " meters)"});
                return std::nullopt;
            }
            if (bevel > 0.0F) {
                tree.shape = mesh_shape(part, operation);
                tree.model = beveled_box(box->size, bevel, segments);
            } else {
                tree.shape = *box;
            }
        } else if (shape == "sphere") {
            auto sphere = component<world::SolidSphere3D>(part, shape, at);
            if (!sphere) {
                return std::nullopt;
            }
            sphere->operation = operation;
            tree.shape = *sphere;
        } else if (shape == "cylinder") {
            auto cylinder = component<world::SolidCylinder3D>(part, shape, at);
            if (!cylinder) {
                return std::nullopt;
            }
            cylinder->operation = operation;
            if (bevel > 0.0F) {
                std::string problem;
                if (cylinder->cone) {
                    problem = "a cone's rim can't be beveled: leave bevel out or cone off";
                } else if (bevel > cylinder->radius) {
                    problem = "is more than the cylinder's radius";
                } else if (bevel * 2.0F > cylinder->height) {
                    problem = "is more than half the cylinder's height";
                } else if (cylinder->sides < 3) {
                    problem = "needs a cylinder of at least 3 sides";
                }
                if (!problem.empty()) {
                    errors_.push_back({at + "/bevel", std::move(problem)});
                    return std::nullopt;
                }
                tree.shape = mesh_shape(part, operation);
                tree.model = beveled_cylinder(cylinder->radius, cylinder->height, cylinder->sides,
                                              bevel, segments, cylinder->smooth_faces);
            } else {
                tree.shape = *cylinder;
            }
        } else if (shape == "torus") {
            auto torus = component<world::SolidTorus3D>(part, shape, at);
            if (!torus) {
                return std::nullopt;
            }
            torus->operation = operation;
            tree.shape = *torus;
        } else if (shape == "polygon") {
            auto polygon = component<world::SolidExtrusion3D>(part, shape, at);
            if (!polygon) {
                return std::nullopt;
            }
            polygon->operation = operation;
            polygon->path_local = true;
            if (const json::Value* path = part.find("path"); path != nullptr) {
                world::Spline3D curve;
                std::string field;
                if (auto read = world::from_json(scratch_, *path, curve, field); !read) {
                    errors_.push_back({at + "/path" + field, read.error().message});
                    return std::nullopt;
                }
                if (polygon->mode == "path" && curve.points.size() < 2) {
                    errors_.push_back({at + "/path/points", "has fewer than 2 points: the "
                                                            "polygon needs a curve to follow"});
                    return std::nullopt;
                }
                tree.path = std::move(curve);
            } else if (polygon->mode == "path") {
                errors_.push_back({at, "is in path mode with no path: give it one"});
                return std::nullopt;
            }
            tree.shape = *polygon;
        } else if (shape == "capsule" || shape == "prism") {
            Primitive primitive;
            if (shape == "capsule") {
                auto capsule = component<world::CapsuleGeometry>(part, shape, at, false);
                if (!capsule) {
                    return std::nullopt;
                }
                primitive = *capsule;
            } else {
                auto prism = component<world::PrismGeometry>(part, shape, at, false);
                if (!prism) {
                    return std::nullopt;
                }
                primitive = *prism;
            }
            if (auto checked = check_primitive(primitive); !checked) {
                errors_.push_back({at, checked.error().message});
                return std::nullopt;
            }
            tree.shape = mesh_shape(part, operation);
            tree.primitive = primitive;
        }
        return tree;
    }

    world::World scratch_{builtin_components()};
    std::vector<json::ValidationError>& errors_;
    std::map<std::string, world::Surface3D, std::less<>> materials_;
    std::size_t shapes_ = 0;
    bool too_many_ = false;
};

// An attachment point: its name, the root it is placed in (into Read::roots, or -1 for the
// model's origin) and where.
struct Point {
    std::string name;
    int root = -1;
    world::Affine3D place;
};

// The recipe with its expressions worked out and its parts read, and every error on the way.
struct Read {
    json::Value doc;
    std::vector<Root> roots;
    std::vector<Point> points;
    std::map<std::string, world::Surface3D, std::less<>> materials;
    json::Value checks; // null for none
};

// A top-level part that is another model file: a root for it and each copy its array makes.
// Named after the file without its folders and suffix unless it has a name.
void read_model_part(const json::Value& part, const std::string& at, const std::string& path,
                     NameSet& taken, std::vector<json::ValidationError>& errors,
                     std::vector<Root>& roots) {
    bool fits = true;
    for (const auto& [key, value] : part.as_object()) {
        if (key != "name" && key != "model" && key != "position" && key != "rotation" &&
            key != "scale" && key != "array") {
            errors.push_back({at + "/" + json::pointer_escape(key),
                              "a model part takes only name, position, rotation, scale and "
                              "array; its model has its own shapes and materials"});
            fits = false;
        }
    }
    if (!fits) {
        return;
    }
    std::string name;
    if (const json::Value* given = part.find("name"); given != nullptr) {
        name = given->as_string();
    } else {
        name = path.substr(path.find_last_of('/') + 1);
        name = name.substr(0, name.find('.'));
    }
    std::int64_t count = 1;
    world::Affine3D step;
    if (const json::Value* array = part.find("array"); array != nullptr) {
        count = static_cast<std::int64_t>(array->find("count")->as_double());
        step = transform_of(*array);
    }
    world::Affine3D place = transform_of(part);
    for (std::int64_t i = 0; i < count; ++i) {
        Root root;
        root.name = unique_name(taken, name);
        root.place = place;
        root.model = path;
        root.at = at;
        roots.push_back(std::move(root));
        place = step * place;
    }
}

// The material file a recipe's material names, alone or under extends, or "".
std::string material_file(const json::Value& material) {
    if (material.is_string()) {
        return material.as_string();
    }
    const json::Value* extends = material.is_object() ? material.find("extends") : nullptr;
    return extends != nullptr && extends->is_string() ? extends->as_string() : std::string();
}

// The JSON Pointer of the first material that names a material file, or "".
std::string first_material_file(const json::Value& doc) {
    const json::Value* materials = doc.is_object() ? doc.find("materials") : nullptr;
    if (materials == nullptr || !materials->is_object()) {
        return {};
    }
    for (const auto& [name, material] : materials->as_object()) {
        if (!material_file(material).empty()) {
            return "/materials/" + json::pointer_escape(name);
        }
    }
    return {};
}

// Turns each material that names a material file into the file's fields with its own over them,
// the file read through files. Without files only the material's own fields are kept, as when
// a recipe is checked on its own.
void resolve_materials(json::Value& doc, const ModelReader& files,
                       std::vector<json::ValidationError>& errors) {
    json::Value* materials = doc.find("materials");
    if (materials == nullptr) {
        return;
    }
    for (auto& [name, material] : materials->as_object()) {
        const std::string file = material_file(material);
        if (file.empty()) {
            continue;
        }
        const std::string at = "/materials/" + json::pointer_escape(name);
        if (!file.ends_with(kStandardMaterialSuffix)) {
            errors.push_back({material.is_string() ? at : at + "/extends",
                              quoted(file) + " isn't a material file (" +
                                  std::string(kStandardMaterialSuffix) + ")"});
            continue;
        }
        json::Value over = material.is_string() ? json::Value(json::Object{}) : material;
        over.as_object().erase("extends");
        if (!files) {
            material = std::move(over);
            continue;
        }
        auto text = files(file);
        if (!text) {
            errors.push_back({at, quoted(file) + " could not be read: " + text.error().message});
            continue;
        }
        auto parsed = json::parse(text.value());
        if (!parsed) {
            errors.push_back({at, quoted(file) + ": " + parsed.error().message});
            continue;
        }
        if (const std::vector<json::ValidationError> wrong =
                validate_standard_material(parsed.value());
            !wrong.empty()) {
            errors.push_back(
                {at, quoted(file) +
                         (wrong.front().path.empty() ? "" : " at " + wrong.front().path) + ": " +
                         wrong.front().message});
            continue;
        }
        json::Value fields = standard_material_fields(parsed.value());
        for (auto& [field, value] : over.as_object()) {
            fields[field] = std::move(value);
        }
        material = std::move(fields);
    }
}

// The recipe with its materials' old field names, and those of its forms' materials, made current.
json::Value current_recipe_names(const json::Value& doc) {
    json::Value out = doc;
    const auto upgrade = [](json::Value& holder) {
        json::Value* materials = holder.is_object() ? holder.find("materials") : nullptr;
        if (materials == nullptr || !materials->is_object()) {
            return;
        }
        for (auto& [name, material] : materials->as_object()) {
            material = current_material_names(material);
        }
    };
    upgrade(out);
    for (const std::string_view group : {kVariants, kQuality}) {
        json::Value* forms = out.is_object() ? out.find(group) : nullptr;
        if (forms != nullptr && forms->is_object()) {
            for (auto& [name, form] : forms->as_object()) {
                upgrade(form);
            }
        }
    }
    return out;
}

Read read_recipe(const json::Value& written, std::vector<json::ValidationError>& errors,
                 const ModelReader& files) {
    Read out;
    out.doc = current_recipe_names(written);
    const json::Value& doc = out.doc;
    if (auto loose = json::validate(doc, model_recipe_schema()); !loose.empty()) {
        errors = std::move(loose);
        return out;
    }
    // A prop kind's block is read by prop.hpp, not by the build.
    out.doc.as_object().erase("prop");
    // Forms are checked as the recipes they make (validate_model_recipe).
    out.doc.as_object().erase(std::string(kVariants));
    out.doc.as_object().erase(std::string(kQuality));
    // Checks are read as written, once the model is built.
    if (const json::Value* checks = out.doc.find("checks"); checks != nullptr) {
        out.checks = *checks;
        out.doc.as_object().erase("checks");
    }
    Evaluator(out.doc, errors).run();
    static const json::Value strict = make_schema(false);
    if (auto checked = json::validate(out.doc, strict); !checked.empty()) {
        errors.insert(errors.end(), checked.begin(), checked.end());
        return out;
    }
    resolve_materials(out.doc, files, errors);
    if (!errors.empty()) {
        return out;
    }
    Reader reader(errors);
    reader.read_materials(out.doc);
    out.materials = reader.materials();
    NameSet taken = node_names();
    const json::Array& parts = out.doc.find("parts")->as_array();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const json::Value& part = parts[i];
        const std::string at = "/parts/" + std::to_string(i);
        std::string name = "combiner";
        if (const json::Value* given = part.find("name"); given != nullptr) {
            name = given->as_string();
        } else if (const json::Value* shape = part.find("shape"); shape != nullptr) {
            name = shape->as_string();
        }
        if (const json::Value* model = part.find("model"); model != nullptr) {
            read_model_part(part, at, model->as_string(), taken, errors, out.roots);
            continue;
        }
        for (CsgTree& tree : reader.read_part(part, at, std::nullopt)) {
            Root root;
            root.name = unique_name(taken, name);
            root.place = tree.local;
            tree.local = {};
            root.tree = std::move(tree);
            root.at = at;
            out.roots.push_back(std::move(root));
        }
    }
    const json::Value* points = out.doc.find("points");
    if (points == nullptr) {
        return out;
    }
    std::vector<std::string> roots;
    roots.reserve(out.roots.size());
    for (const Root& root : out.roots) {
        roots.push_back(root.name);
    }
    for (std::size_t i = 0; i < points->as_array().size(); ++i) {
        const json::Value& given = points->as_array()[i];
        const std::string at = "/points/" + std::to_string(i);
        Point point;
        point.name = given.find("name")->as_string();
        // Kept as given, so the name a BoneSocket3D gives is the one the node has.
        if (taken.contains(point.name)) {
            errors.push_back({at + "/name", "a part or point is already named " +
                                                quoted(point.name) +
                                                "; give each point a name of its own"});
            continue;
        }
        if (unique_name(taken, point.name) != point.name) {
            errors.push_back({at + "/name", "a node name can't hold . : @ / \" or %"});
            continue;
        }
        if (const json::Value* part = given.find("part"); part != nullptr) {
            const std::string& name = part->as_string();
            const auto found = std::ranges::find(roots, name);
            if (found == roots.end()) {
                std::string message = "names no part: the parts are";
                for (std::size_t r = 0; r < roots.size(); ++r) {
                    message += (r == 0 ? " " : ", ") + roots[r];
                }
                if (const std::string_view near = closest_match(name, roots); !near.empty()) {
                    message = "names no part (did you mean " + quoted(near) + "?)";
                }
                errors.push_back({at + "/part", std::move(message)});
                continue;
            }
            point.root = static_cast<int>(found - roots.begin());
        }
        point.place = transform_of(given);
        out.points.push_back(std::move(point));
    }
    return out;
}

// A placed node's position, rotation and scale, as a ModelNode keeps them.
void decompose(const world::Affine3D& place, ModelNode& node) {
    const auto length = [](Vec3 v) { return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z)); };
    node.position = place.origin;
    node.scale = {length(place.x), length(place.y), length(place.z)};
    const Vec3 c = cross(place.x, place.y);
    if ((c.x * place.z.x) + (c.y * place.z.y) + (c.z * place.z.z) < 0.0F) {
        node.scale.x = -node.scale.x;
    }
    world::Affine3D rotation;
    rotation.x = node.scale.x != 0.0F ? place.x * (1.0F / node.scale.x) : Vec3{1.0F, 0.0F, 0.0F};
    rotation.y = node.scale.y != 0.0F ? place.y * (1.0F / node.scale.y) : Vec3{0.0F, 1.0F, 0.0F};
    rotation.z = node.scale.z != 0.0F ? place.z * (1.0F / node.scale.z) : Vec3{0.0F, 0.0F, 1.0F};
    node.rotation = world::quaternion(world::euler(rotation));
}

// The image index of a texture path, adding it to the model's images.
int image_of(Model& model, std::string& path) {
    if (path.empty()) {
        return -1;
    }
    const auto found = std::ranges::find_if(
        model.images, [&](const ModelImage& image) { return image.path == path; });
    const int index = found != model.images.end() ? static_cast<int>(found - model.images.begin())
                                                  : static_cast<int>(model.images.size());
    if (found == model.images.end()) {
        model.images.push_back({.path = path, .image = {}});
    }
    path.clear();
    return index;
}

} // namespace

void add_model(Model& into, const Model& from, int parent, const world::Affine3D& place,
               NameSet& taken) {
    std::vector<int> images;
    for (const ModelImage& image : from.images) {
        const auto found = image.path.empty()
                               ? into.images.end()
                               : std::ranges::find_if(into.images, [&](const ModelImage& had) {
                                     return had.path == image.path;
                                 });
        images.push_back(static_cast<int>(found - into.images.begin()));
        if (found == into.images.end()) {
            into.images.push_back(image);
        }
    }
    const auto image = [&](int index) {
        return index < 0 ? -1 : images[static_cast<std::size_t>(index)];
    };
    // A material the model has already, as another copy of the same part brings, is shared.
    std::vector<int> materials;
    for (ModelMaterial material : from.materials) {
        material.albedo_image = image(material.albedo_image);
        material.metallic_image = image(material.metallic_image);
        material.roughness_image = image(material.roughness_image);
        material.normal_image = image(material.normal_image);
        material.emission_image = image(material.emission_image);
        const auto same = [&](const ModelMaterial& had) {
            return had.name == material.name && had.standard == material.standard &&
                   had.albedo_image == material.albedo_image &&
                   had.metallic_image == material.metallic_image &&
                   had.roughness_image == material.roughness_image &&
                   had.normal_image == material.normal_image &&
                   had.emission_image == material.emission_image;
        };
        const auto found = std::ranges::find_if(into.materials, same);
        materials.push_back(static_cast<int>(found - into.materials.begin()));
        if (found == into.materials.end()) {
            into.materials.push_back(std::move(material));
        }
    }
    const std::size_t meshes = into.meshes.size();
    for (ModelMesh mesh : from.meshes) {
        for (ModelSurface& surface : mesh.surfaces) {
            if (surface.material >= 0) {
                surface.material = materials[static_cast<std::size_t>(surface.material)];
            }
        }
        into.meshes.push_back(std::move(mesh));
    }
    const auto nodes = static_cast<int>(into.nodes.size());
    for (ModelNode node : from.nodes) {
        node.name = unique_name(taken, node.name);
        node.parent = node.parent < 0 ? parent : node.parent + nodes;
        into.nodes.push_back(std::move(node));
    }
    const auto skins = static_cast<int>(into.skins.size());
    for (ModelSkin skin : from.skins) {
        for (std::size_t& joint : skin.joints) {
            joint += static_cast<std::size_t>(nodes);
        }
        into.skins.push_back(std::move(skin));
    }
    for (ModelPart part : from.parts) {
        part.mesh += meshes;
        if (part.skin >= 0) {
            part.skin += skins;
        }
        if (part.node_index >= 0) {
            part.node_index += nodes;
            part.node = into.nodes[static_cast<std::size_t>(part.node_index)].name;
        } else {
            ModelNode node;
            node.name = unique_name(taken, part.node.empty() ? "mesh" : part.node);
            node.parent = parent;
            decompose(part.transform, node);
            part.node = node.name;
            part.node_index = static_cast<int>(into.nodes.size());
            into.nodes.push_back(std::move(node));
        }
        part.transform = place * part.transform;
        into.parts.push_back(std::move(part));
    }
    // What it collides as comes with it, where it is placed.
    for (ModelCollision collision : from.collision) {
        for (Vec3& point : collision.points) {
            point = place.apply(point);
        }
        if (collision.node_index >= 0) {
            collision.node_index += nodes;
            collision.node = into.nodes[static_cast<std::size_t>(collision.node_index)].name;
        }
        into.collision.push_back(std::move(collision));
    }
}

namespace {

Model build(const Read& read, std::vector<json::ValidationError>* problems,
            const ModelPartLoader& load, std::vector<json::ValidationError>* failures) {
    Model model;
    NameSet taken = node_names();
    for (const Root& root : read.roots) {
        taken.insert(root.name);
    }
    for (const Point& point : read.points) {
        taken.insert(point.name);
    }
    std::vector<int> root_nodes;
    std::vector<world::Surface3D> made;
    const auto material_index = [&](const SurfaceMaterial& material) {
        if (!material.standard) {
            return -1;
        }
        const auto found = std::ranges::find(made, *material.standard);
        if (found != made.end()) {
            return static_cast<int>(found - made.begin());
        }
        made.push_back(*material.standard);
        ModelMaterial out;
        for (const auto& [name, standard] : read.materials) {
            if (standard == *material.standard) {
                out.name = name;
                break;
            }
        }
        out.standard = *material.standard;
        out.albedo_image = image_of(model, out.standard.albedo_texture);
        out.metallic_image = image_of(model, out.standard.metallic_texture);
        out.roughness_image = image_of(model, out.standard.roughness_texture);
        out.normal_image = image_of(model, out.standard.normal_texture);
        out.emission_image = image_of(model, out.standard.emission_texture);
        model.materials.push_back(std::move(out));
        return static_cast<int>(model.materials.size() - 1);
    };
    for (const Root& root : read.roots) {
        if (!root.model.empty()) {
            ModelNode node;
            node.name = root.name;
            decompose(root.place, node);
            const int index = static_cast<int>(model.nodes.size());
            root_nodes.push_back(index);
            model.nodes.push_back(node);
            if (!load) {
                continue;
            }
            Result<Model> part = load(root.model);
            if (!part) {
                if (failures != nullptr) {
                    failures->push_back({root.at + "/model", quoted(root.model) + " didn't load: " +
                                                                 part.error().message});
                }
                continue;
            }
            add_model(model, part.value(), index, root.place, taken);
            continue;
        }
        const std::shared_ptr<const CsgMesh> mesh = csg_mesh(root.tree);
        if (problems != nullptr) {
            for (const Problem& problem : mesh->problems) {
                problems->push_back({problem.path, problem.message});
            }
        }
        ModelMesh out;
        out.name = root.name;
        for (const MeshSurface& surface : mesh->surfaces) {
            ModelSurface made_surface;
            made_surface.vertices = surface.vertices;
            made_surface.indices = surface.indices;
            made_surface.material = material_index(surface.material);
            out.surfaces.push_back(std::move(made_surface));
        }
        ModelNode node;
        node.name = root.name;
        decompose(root.place, node);
        const int index = static_cast<int>(model.nodes.size());
        root_nodes.push_back(index);
        model.nodes.push_back(node);
        world::Transform3D rest;
        rest.position = node.position;
        rest.rotation = world::euler(world::rotation_basis(node.rotation));
        rest.scale = node.scale;
        model.parts.push_back({.node = root.name,
                               .mesh = model.meshes.size(),
                               .transform = world::affine(rest),
                               .node_index = index});
        model.meshes.push_back(std::move(out));
    }
    // Points after the parts, each under its part's node, so the parts keep their indices.
    for (const Point& point : read.points) {
        ModelNode node;
        node.name = point.name;
        node.parent = point.root >= 0 ? root_nodes[static_cast<std::size_t>(point.root)] : -1;
        decompose(point.place, node);
        model.nodes.push_back(node);
    }
    return model;
}

// The parts named name under parts (top-level or children), as (array, index) pairs.
void find_parts(json::Value& parts, std::string_view name,
                std::vector<std::pair<json::Array*, std::size_t>>& found,
                std::vector<std::string>& names) {
    if (!parts.is_array()) {
        return;
    }
    json::Array& array = parts.as_array();
    for (std::size_t i = 0; i < array.size(); ++i) {
        json::Value& part = array[i];
        if (!part.is_object()) {
            continue;
        }
        if (const json::Value* given = part.find("name"); given != nullptr && given->is_string()) {
            if (given->as_string() == name) {
                found.emplace_back(&array, i);
            }
            names.push_back(given->as_string());
        }
        if (json::Value* children = part.find("children"); children != nullptr) {
            find_parts(*children, name, found, names);
        }
    }
}

std::string unknown(std::string_view what, std::string_view name,
                    const std::vector<std::string>& names) {
    std::string message = "the recipe has no " + std::string(what) + " " + quoted(name);
    if (names.empty()) {
        message += "; it has none";
    } else if (const std::string_view near = closest_match(name, names); !near.empty()) {
        message += " (did you mean " + quoted(near) + "?)";
    }
    return message;
}

} // namespace

std::vector<std::string> recipe_forms(const json::Value& doc, std::string_view group) {
    std::vector<std::string> names;
    const json::Value* forms = doc.is_object() ? doc.find(group) : nullptr;
    if (forms != nullptr && forms->is_object()) {
        for (const auto& entry : forms->as_object()) {
            names.push_back(entry.first);
        }
    }
    return names;
}

Result<json::Value> recipe_form(const json::Value& written, std::string_view group,
                                std::string_view name) {
    const json::Value doc = current_recipe_names(written);
    const auto failed = [](const std::string& at, const std::string& message) {
        return make_error(ErrorCode::InvalidArgument, at + ": " + message);
    };
    const std::string what = group == kVariants ? "variant" : "quality tier";
    const json::Value* forms = doc.is_object() ? doc.find(group) : nullptr;
    const json::Value* form = forms != nullptr && forms->is_object() ? forms->find(name) : nullptr;
    if (form == nullptr || !form->is_object()) {
        return make_error(ErrorCode::NotFound, unknown(what, name, recipe_forms(doc, group)));
    }
    const std::string at = "/" + std::string(group) + "/" + std::string(name);
    json::Value out = doc;
    out.as_object().erase(std::string(group));
    if (const json::Value* parameters = form->find("parameters"); parameters != nullptr) {
        std::vector<std::string> names;
        if (const json::Value* known = out.find("parameters"); known != nullptr) {
            for (const auto& entry : known->as_object()) {
                names.push_back(entry.first);
            }
        }
        for (const auto& [parameter, value] : parameters->as_object()) {
            if (std::ranges::find(names, parameter) == names.end()) {
                std::string where = at;
                where += "/parameters/";
                where += parameter;
                return failed(where, unknown("parameter", parameter, names));
            }
            out["parameters"][parameter] = value;
        }
    }
    if (const json::Value* materials = form->find("materials"); materials != nullptr) {
        for (const auto& [material, fields] : materials->as_object()) {
            json::Value& into = out["materials"][material];
            if (fields.is_string()) {
                into = json::Object{{"extends", fields}};
                continue;
            }
            if (into.is_string()) {
                into = json::Object{{"extends", into}};
            }
            for (const auto& [field, value] : fields.as_object()) {
                into[field] = value;
            }
        }
    }
    if (const json::Value* parts = form->find("parts"); parts != nullptr) {
        for (const auto& [part, change] : parts->as_object()) {
            std::vector<std::pair<json::Array*, std::size_t>> found;
            std::vector<std::string> names;
            find_parts(out["parts"], part, found, names);
            if (found.empty()) {
                std::string where = at;
                where += "/parts/";
                where += part;
                return failed(where, unknown("part", part, names));
            }
            // Removed from the back, so the indices before stay right.
            for (const auto& [array, index] : std::views::reverse(found)) {
                if (change.is_null()) {
                    array->erase(array->begin() + static_cast<std::ptrdiff_t>(index));
                    continue;
                }
                for (const auto& [field, value] : change.as_object()) {
                    (*array)[index][field] = value;
                }
            }
        }
        if (out["parts"].as_array().empty()) {
            return failed(at + "/parts", "it leaves the recipe no parts");
        }
    }
    if (const json::Value* checks = form->find("checks"); checks != nullptr) {
        for (const auto& [check, value] : checks->as_object()) {
            out["checks"][check] = value;
        }
    }
    return out;
}

namespace {

// Every form's errors, each at the form, saying where in the recipe it made them.
void check_forms(const json::Value& doc, const ModelPartLoader& load, const ModelReader& files,
                 std::vector<json::ValidationError>& errors) {
    for (const std::string_view group : {kQuality, kVariants}) {
        for (const std::string& name : recipe_forms(doc, group)) {
            const std::string at = "/" + std::string(group) + "/" + name;
            auto applied = recipe_form(doc, group, name);
            if (!applied) {
                const std::string& message = applied.error().message;
                const std::size_t colon = message.find(": ");
                errors.push_back({message.substr(0, colon), message.substr(colon + 2)});
                continue;
            }
            applied.value().as_object().erase(std::string(kVariants));
            applied.value().as_object().erase(std::string(kQuality));
            for (const json::ValidationError& error :
                 validate_model_recipe(applied.value(), load, files)) {
                errors.push_back(
                    {at, (error.path.empty() ? "" : error.path + ": ") + error.message});
            }
        }
    }
}

} // namespace

json::Value model_recipe_schema() {
    static const json::Value schema = make_schema(true);
    return schema;
}

std::vector<json::ValidationError> validate_model_recipe(const json::Value& doc,
                                                         const ModelPartLoader& load,
                                                         const ModelReader& files) {
    std::vector<json::ValidationError> errors;
    const Read read = read_recipe(doc, errors, files);
    if (!errors.empty()) {
        return errors;
    }
    const Model model = build(read, &errors, load, &errors);
    if (!errors.empty()) {
        return errors;
    }
    for (json::ValidationError& error : check_model_against(model, read.checks)) {
        error.path = "/checks" + error.path;
        errors.push_back(std::move(error));
    }
    if (errors.empty()) {
        check_forms(doc, load, files, errors);
    }
    return errors;
}

Result<Model> build_model_recipe(const json::Value& doc, const ModelPartLoader& load,
                                 const ModelReader& files) {
    std::vector<json::ValidationError> errors;
    if (!files) {
        if (const std::string at = first_material_file(doc); !at.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              at + ": a material file is read from the project: load the recipe "
                                   "as a model, through its Model3D or load_model");
        }
    }
    const Read read = read_recipe(doc, errors, files);
    const auto failed = [&] {
        return make_error(
            ErrorCode::InvalidArgument,
            (errors.front().path.empty() ? std::string() : errors.front().path + ": ") +
                errors.front().message);
    };
    if (!errors.empty()) {
        return failed();
    }
    if (!load) {
        for (const Root& root : read.roots) {
            if (!root.model.empty()) {
                errors.push_back({root.at + "/model",
                                  "a model part's file is read from the project: load the "
                                  "recipe as a model, through its Model3D or load_model"});
                return failed();
            }
        }
    }
    Model model = build(read, nullptr, load, &errors);
    if (!errors.empty()) {
        return failed();
    }
    return model;
}

} // namespace slash::scene3d
