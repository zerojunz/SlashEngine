// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::importer {


[[nodiscard]] std::string lowercase(std::string_view text);
[[nodiscard]] std::size_t extension_start(std::string_view path);
[[nodiscard]] std::string extension_of(std::string_view path);
[[nodiscard]] std::string without_extension(std::string_view path);
[[nodiscard]] std::string file_stem(std::string_view path);
[[nodiscard]] std::string snake_case(std::string_view name, std::size_t limit = 64);
[[nodiscard]] std::optional<std::int64_t> parse_int(std::string_view text);
[[nodiscard]] std::vector<std::string_view> split_path(std::string_view text, char separator = '/');
[[nodiscard]] std::string join(const std::vector<std::string>& items, std::string_view separator);

template <typename Range, typename T>
[[nodiscard]] bool contains(const Range& range, const T& value) {
    return std::ranges::find(range, value) != std::ranges::end(range);
}

[[nodiscard]] bool is_texture_file(std::string_view extension);
[[nodiscard]] bool is_sound_file(std::string_view extension);
[[nodiscard]] bool is_font_file(std::string_view extension);
[[nodiscard]] bool is_data_file(std::string_view extension);
[[nodiscard]] std::string unsupported_asset(std::string_view extension);

[[nodiscard]] bool is_model_file(std::string_view extension);

[[nodiscard]] std::optional<std::pair<int, int>> png_size(std::string_view bytes);

bool remove_pointer(json::Value& root, std::string_view pointer);

[[nodiscard]] bool pointer_within(const std::vector<std::string>& pointers,
                                  std::string_view pointer);


[[nodiscard]] inline Error invalid_argument(std::string message) {
    return Error{.code = ErrorCode::InvalidArgument, .message = std::move(message)};
}


[[nodiscard]] inline bool is_identifier_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

[[nodiscard]] inline std::string_view trim_blanks(std::string_view text) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!text.empty() && blank(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && blank(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

[[nodiscard]] inline json::Value mouse_binding(std::string_view button) {
    json::Value binding;
    binding["type"] = "mouse_button";
    binding["button"] = button;
    return binding;
}

[[nodiscard]] inline json::Value pad_button(std::string_view button) {
    json::Value binding;
    binding["type"] = "joypad_button";
    binding["button"] = button;
    return binding;
}

[[nodiscard]] inline json::Value pad_motion(std::string_view axis, int value) {
    json::Value binding;
    binding["type"] = "joypad_motion";
    binding["axis"] = axis;
    binding["axis_value"] = value;
    return binding;
}


[[nodiscard]] double tidy_number(double value);

using Quaternion = std::array<double, 4>;

[[nodiscard]] std::array<double, 3> basis_euler(const std::array<std::array<double, 3>, 3>& m);
[[nodiscard]] std::array<double, 3> quaternion_euler(const Quaternion& q);
[[nodiscard]] Quaternion euler_quaternion(const std::array<double, 3>& euler);


struct Existing {
    std::optional<std::string> project;
    std::optional<std::string> work;
    std::map<std::string, std::string> code;
};

[[nodiscard]] std::string gameplay_folder(const std::optional<std::string>& project);


class Problems {
public:
    void add(const std::string& what, const std::string& where, const std::string& why = {});
    [[nodiscard]] json::Array to_json() const;

private:
    struct Entry {
        int count = 0;
        std::string where;
        std::string why;
        std::vector<std::string> also;
    };
    static constexpr std::size_t kAlso = 8;
    std::map<std::string, Entry> entries_;
};


struct PortTask {
    std::string link;
    std::string name;
    std::string summary;
    std::string text;
    std::vector<std::string> links;
    std::string engine;
};

struct PortTasks {
    std::string file;
    std::vector<std::string> ids;
};

[[nodiscard]] PortTasks write_port_tasks(const std::optional<std::string>& existing,
                                         const std::vector<PortTask>& tasks);

}
