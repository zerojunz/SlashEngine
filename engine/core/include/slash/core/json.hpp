#pragma once

#include "slash/core/result.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::json {

enum class Type : std::uint8_t { Null, Bool, Int, Double, String, Array, Object };

[[nodiscard]] std::string_view to_string(Type type) noexcept;

class Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value, std::less<>>;

class Value {
public:
    Value() noexcept = default;
    Value(std::nullptr_t) noexcept {}
    Value(bool value) : data_(value) {}

    template <std::integral T>
        requires(!std::same_as<T, bool>)
    Value(T value) {
        if constexpr (std::unsigned_integral<T> && sizeof(T) >= sizeof(std::int64_t)) {
            if (value > static_cast<T>(std::numeric_limits<std::int64_t>::max())) {
                data_ = static_cast<double>(value);
                return;
            }
        }
        data_ = static_cast<std::int64_t>(value);
    }

    Value(double value) : data_(value) {}

    Value(float value);

    Value(const char* text) : data_(std::string(text)) {}
    Value(std::string_view text) : data_(std::string(text)) {}
    Value(std::string text) : data_(std::move(text)) {}
    Value(Array items) : data_(std::move(items)) {}
    Value(Object members) : data_(std::move(members)) {}

    [[nodiscard]] Type type() const noexcept { return static_cast<Type>(data_.index()); }
    [[nodiscard]] bool is_null() const noexcept { return type() == Type::Null; }
    [[nodiscard]] bool is_bool() const noexcept { return type() == Type::Bool; }
    [[nodiscard]] bool is_int() const noexcept { return type() == Type::Int; }
    [[nodiscard]] bool is_double() const noexcept { return type() == Type::Double; }
    [[nodiscard]] bool is_number() const noexcept { return is_int() || is_double(); }
    [[nodiscard]] bool is_string() const noexcept { return type() == Type::String; }
    [[nodiscard]] bool is_array() const noexcept { return type() == Type::Array; }
    [[nodiscard]] bool is_object() const noexcept { return type() == Type::Object; }

    [[nodiscard]] bool is_integral() const noexcept;

    [[nodiscard]] bool as_bool() const;
    [[nodiscard]] std::int64_t as_int() const;
    [[nodiscard]] double as_double() const;
    [[nodiscard]] const std::string& as_string() const;
    [[nodiscard]] const Array& as_array() const;
    [[nodiscard]] Array& as_array();
    [[nodiscard]] const Object& as_object() const;
    [[nodiscard]] Object& as_object();

    [[nodiscard]] const Value* find(std::string_view key) const;
    [[nodiscard]] Value* find(std::string_view key);

    Value& operator[](std::string_view key);

    void push_back(Value item);

    [[nodiscard]] std::size_t size() const noexcept;

    friend bool operator==(const Value& a, const Value& b);

private:
    std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Array, Object> data_;
};

[[nodiscard]] Result<Value> parse(std::string_view text);

enum class Style : std::uint8_t {
    Pretty,
    Compact,
};

[[nodiscard]] std::string write(const Value& value, Style style = Style::Pretty);

[[nodiscard]] std::string string_at(const Value& object, std::string_view key);

[[nodiscard]] std::string pointer_escape(std::string_view key);

[[nodiscard]] std::string pointer_unescape(std::string_view segment);

[[nodiscard]] std::string pointer_first_key(std::string_view pointer);

[[nodiscard]] std::size_t heap_bytes(const Value& value);
[[nodiscard]] std::size_t heap_bytes(const std::string& text);

}
