#pragma once


#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/npc/npc.hpp"

#include <string>
#include <string_view>
#include <utility>

namespace slash::npc::detail {

bool read_int(std::string_view text, int& out);
std::string read_condition(const json::Value& value, Compare& compare, int& out);
std::string read_effect(const json::Value& value, bool& add, int& out);
bool meets(Compare compare, int value, int against);
int added(int value, int change);
asset::Assets* assets_of(const world::World& world);

inline json::Value facts_map_schema(std::string_view description) {
    json::Value out;
    out["type"] = "object";
    out["description"] = description;
    out["additionalProperties"]["type"] = json::Array{"boolean", "integer", "string"};
    return out;
}

inline json::Value conditions_schema(std::string_view description) {
    json::Value one;
    one["type"] = json::Array{"boolean", "integer", "string"};
    json::Value list;
    list["type"] = "array";
    list["minItems"] = 1;
    list["items"] = one;
    json::Value out;
    out["type"] = "object";
    out["description"] = description;
    out["additionalProperties"]["anyOf"] = json::Array{std::move(one), std::move(list)};
    return out;
}

}
