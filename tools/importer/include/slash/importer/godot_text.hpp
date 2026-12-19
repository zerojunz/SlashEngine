#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::importer::godot {

struct Value {
    enum class Kind : std::uint8_t {
        Nil,
        Bool,
        Int,
        Float,
        String,
        StringName,
        Array,
        Dictionary,
        Call
    };

    struct Entry;

    Kind kind = Kind::Nil;
    bool boolean = false;
    std::int64_t integer = 0;
    double real = 0.0;
    std::string text;
    std::vector<Value> items;
    std::vector<Entry> entries;

    [[nodiscard]] bool is_number() const noexcept {
        return kind == Kind::Int || kind == Kind::Float;
    }
    [[nodiscard]] bool is_string() const noexcept {
        return kind == Kind::String || kind == Kind::StringName;
    }
    [[nodiscard]] bool is_call(std::string_view name) const noexcept {
        return kind == Kind::Call && text == name;
    }
    [[nodiscard]] double number() const noexcept;
    [[nodiscard]] const Value* get(std::string_view key) const;
    [[nodiscard]] std::optional<std::string> string_argument() const;
    [[nodiscard]] std::optional<std::vector<double>> numbers() const;
};

struct Value::Entry {
    Value key;
    Value value;
};

[[nodiscard]] Result<Value> parse_value(std::string_view text);

struct Section {
    std::string tag;
    std::vector<std::pair<std::string, Value>> fields;
    std::vector<std::pair<std::string, Value>> properties;
    int line = 0;

    [[nodiscard]] const Value* field(std::string_view name) const;
    [[nodiscard]] const Value* property(std::string_view name) const;
    [[nodiscard]] std::string field_string(std::string_view name) const;
};

[[nodiscard]] Result<std::vector<Section>> parse_resource(std::string_view text);

[[nodiscard]] Result<std::vector<Section>> parse_project_settings(std::string_view text);

[[nodiscard]] std::string write_value(const Value& value);

[[nodiscard]] std::string write_resource(const std::vector<Section>& sections);

[[nodiscard]] std::string write_project_settings(const std::vector<Section>& sections);

}
