#include "slash/world/shapes.hpp"

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

namespace {

json::Value build_shapes_schema() {
    auto parsed = json::parse(R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "SlashEngine learned shape space",
  "type": "object",
  "required": ["base", "modes", "glb"],
  "additionalProperties": false,
  "properties": {
    "format": {"type": "integer", "enum": [1], "description": "File format version (1)."},
    "base": {"type": "string", "minLength": 1, "description": "Face base cache key this space was learned on."},
    "glb": {"type": "string", "pattern": "\\.glb$", "description": "Companion .shapes.glb holding one morph target per mode."},
    "modes": {
      "type": "array",
      "minItems": 1,
      "description": "Principal shape modes in descending variance order.",
      "items": {
        "type": "object",
        "required": ["name", "sigma_mm"],
        "additionalProperties": false,
        "properties": {
          "name": {"type": "string", "minLength": 1, "description": "Mode name, such as mode_00."},
          "sigma_mm": {"type": "number", "minimum": 0, "description": "One-sigma L2 displacement norm in millimetres."}
        }
      }
    },
    "skin": {
      "type": "object",
      "additionalProperties": false,
      "description": "Optional per-region skin statistics learned from fitted faces.",
      "properties": {
        "regions": {
          "type": "object",
          "description": "Per-region skin statistics.",
          "additionalProperties": {
            "type": "object",
            "additionalProperties": false,
            "properties": {
              "melanin": {"type": "number", "minimum": 0, "maximum": 1, "description": "Region melanin level in [0, 1]."},
              "eumelanin": {"type": "number", "minimum": 0, "maximum": 1, "description": "Region eumelanin share in [0, 1]."},
              "blood": {"type": "number", "minimum": 0, "maximum": 1, "description": "Region haemoglobin level in [0, 1]."},
              "pore_mm": {"type": "number", "minimum": 0, "description": "Mean pore radius in millimetres."},
              "pore_spacing_mm": {"type": "number", "minimum": 0, "description": "Mean pore spacing in millimetres."},
              "colour_spread": {"type": "number", "minimum": 0, "description": "Region Oklab colour standard deviation."},
              "colour_mean": {"type": "array", "minItems": 3, "maxItems": 3, "items": {"type": "number"}, "description": "Region mean linear RGB colour."},
              "gloss": {"type": "number", "minimum": 0, "maximum": 1, "description": "Region surface gloss in [0, 1]."}
            }
          }
        }
      }
    }
  }
})");
    if (parsed) {
        return std::move(parsed).value();
    }
    return json::Object{};
}

}

bool is_shapes_path(std::string_view path) {
    return path.ends_with(kShapesSuffix);
}

const json::Value& shapes_schema() {
    static const json::Value kSchema = build_shapes_schema();
    return kSchema;
}

std::vector<json::ValidationError> validate_shapes(const json::Value& doc) {
    std::vector<json::ValidationError> errors = json::validate(doc, shapes_schema());
    if (!errors.empty()) {
        return errors;
    }
    const json::Value* modes = doc.find("modes");
    if (modes != nullptr && modes->is_array()) {
        std::set<std::string> seen;
        const auto& arr = modes->as_array();
        for (std::size_t i = 0; i < arr.size(); ++i) {
            const json::Value* name = arr[i].find("name");
            if (name != nullptr && name->is_string()) {
                if (!seen.insert(name->as_string()).second) {
                    errors.push_back({"/modes/" + std::to_string(i) + "/name",
                                      "duplicate mode name \"" + name->as_string() + "\""});
                }
            }
        }
    }
    return errors;
}

}
