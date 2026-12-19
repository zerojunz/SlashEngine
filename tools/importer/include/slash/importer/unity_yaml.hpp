#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer::unity {

struct Node {
    enum class Kind : std::uint8_t { Scalar, Map, Seq };

    struct Entry;

    Kind kind = Kind::Scalar;
    std::string text;
    std::vector<Entry> entries;
    std::vector<Node> items;
    int line = 0;

    [[nodiscard]] bool is_map() const noexcept { return kind == Kind::Map; }
    [[nodiscard]] bool is_seq() const noexcept { return kind == Kind::Seq; }
    [[nodiscard]] bool is_scalar() const noexcept { return kind == Kind::Scalar; }
    [[nodiscard]] const Node* get(std::string_view key) const;
    [[nodiscard]] Node* get(std::string_view key);
    [[nodiscard]] const Node* path(std::string_view dotted) const;
    [[nodiscard]] std::optional<double> number() const;
    [[nodiscard]] std::optional<std::int64_t> integer() const;
    [[nodiscard]] std::string_view string() const;

    [[nodiscard]] double number_at(std::string_view dotted, double fallback = 0.0) const;
    [[nodiscard]] std::int64_t integer_at(std::string_view dotted, std::int64_t fallback = 0) const;
    [[nodiscard]] bool flag_at(std::string_view dotted, bool fallback = false) const;
    [[nodiscard]] std::string string_at(std::string_view dotted) const;
};

struct Node::Entry {
    std::string key;
    Node value;
};

struct ObjectRef {
    std::int64_t file_id = 0;
    std::string guid;
    int type = 0;

    [[nodiscard]] bool null() const noexcept { return file_id == 0; }
};

[[nodiscard]] std::optional<ObjectRef> object_ref(const Node& node);
[[nodiscard]] std::optional<ObjectRef> object_ref_at(const Node& node, std::string_view dotted);

struct Object {
    int class_id = 0;
    std::int64_t file_id = 0;
    bool stripped = false;
    std::string type;
    Node body;
    int line = 0;
};

[[nodiscard]] Result<std::vector<Object>> parse_file(std::string_view text);

[[nodiscard]] Result<Node> parse_document(std::string_view text);

}
