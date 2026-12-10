#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

// JSON values commands write into their replies.
namespace slash::command {

// One problem a check found: the file, the JSON Pointer in it and what is wrong.
inline json::Value failure(const std::string& file, std::string path, std::string message) {
    json::Value item;
    item["file"] = file;
    item["path"] = std::move(path);
    item["message"] = std::move(message);
    return item;
}

// A number rounded to `places` steps to 1 (1000 by default: three decimals).
static inline double rounded(double value, double places = 1000.0) {
    return std::round(value * places) / places;
}

// A number as text with two decimals, the trailing zeros and point left off.
static inline std::string number_text(double value) {
    std::string text = std::to_string(rounded(value, 100.0));
    while (text.ends_with('0')) {
        text.pop_back();
    }
    if (text.ends_with('.')) {
        text.pop_back();
    }
    return text;
}

// A vector as two numbers, or three unless `flat`, each to three decimals.
static inline json::Value vector_value(Vec3f v, bool flat) {
    json::Array out{rounded(v.x), rounded(v.y)};
    if (!flat) {
        out.emplace_back(rounded(v.z));
    }
    return out;
}

// A number to four decimals, a whole number as an integer.
static inline json::Value short_number(float value) {
    constexpr double kScale = 10000.0;
    const double out = std::round(static_cast<double>(value) * kScale) / kScale;
    if (out == std::floor(out) && std::abs(out) < 1.0e15) {
        return static_cast<std::int64_t>(out);
    }
    return out;
}

// A point as an array of short numbers.
static inline json::Value point_value(Vec2 point) {
    return json::Array{short_number(point.x), short_number(point.y)};
}
static inline json::Value point_value(Vec3 point) {
    return json::Array{short_number(point.x), short_number(point.y), short_number(point.z)};
}

// The point an array of three numbers holds.
static inline Vec3 vec3_of(const json::Value& value) {
    const json::Array& xyz = value.as_array();
    return {static_cast<float>(xyz[0].as_double()), static_cast<float>(xyz[1].as_double()),
            static_cast<float>(xyz[2].as_double())};
}

} // namespace slash::command
