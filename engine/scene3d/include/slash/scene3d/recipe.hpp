#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

inline constexpr std::string_view kModelRecipeSuffix = ".model.json";

inline constexpr std::string_view kVariants = "variants";
inline constexpr std::string_view kQuality = "quality";

[[nodiscard]] json::Value model_recipe_schema();

using ModelPartLoader = std::function<Result<Model>(std::string_view path)>;

[[nodiscard]] std::vector<json::ValidationError>
validate_model_recipe(const json::Value& doc, const ModelPartLoader& load = {},
                      const ModelReader& files = {});

[[nodiscard]] Result<Model> build_model_recipe(const json::Value& doc,
                                               const ModelPartLoader& load = {},
                                               const ModelReader& files = {});

[[nodiscard]] std::vector<std::string> recipe_forms(const json::Value& doc, std::string_view group);

[[nodiscard]] Result<json::Value> recipe_form(const json::Value& written, std::string_view group,
                                              std::string_view name);

}
