#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/world/ragdoll.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::world::detail {

constexpr std::size_t kMaxExtends = 8;

// Reads, parses and validates a recipe file an "extends" names. `needs` starts the message
// said when no file reader was given.
template <class Validate>
Result<json::Value> read_extended_file(const std::string& path, const FileReader& read_file,
                                       std::string_view needs, const Validate& validate) {
    if (!read_file) {
        return make_error(ErrorCode::InvalidArgument, std::string(needs) +
                                                          " needs the project's files to read \"" +
                                                          path + "\"");
    }
    auto text = read_file(path);
    if (!text) {
        return make_error(text.error().code, "\"" + path + "\": " + text.error().message);
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + path + "\": " + parsed.error().message);
    }
    if (const auto errors = validate(parsed.value()); !errors.empty()) {
        return make_error(
            ErrorCode::InvalidArgument,
            "\"" + path + "\": " + (errors.front().path.empty() ? "root" : errors.front().path) +
                ": " + errors.front().message);
    }
    return std::move(parsed).value();
}

// The JSON a recipe's "extends" chain merges to, without it. With `accept_from` a "from" key
// is read when there is no "extends".
template <class Validate>
Result<json::Value> resolve_extends(const json::Value& doc, const FileReader& read_file,
                                    std::vector<std::string>& chain, std::string_view noun,
                                    std::string_view needs, bool accept_from,
                                    const Validate& validate) {
    const json::Value* parent_path = doc.find("extends");
    std::string_view key = "extends";
    if (parent_path == nullptr && accept_from) {
        parent_path = doc.find("from");
        key = "from";
    }
    if (parent_path == nullptr) {
        return doc;
    }
    const std::string& path = parent_path->as_string();
    if (std::ranges::find(chain, path) != chain.end()) {
        return make_error(ErrorCode::InvalidArgument, "\"" + path + "\" extends itself");
    }
    if (chain.size() >= kMaxExtends) {
        return make_error(ErrorCode::InvalidArgument, std::string(noun) +
                                                          " extend others at most " +
                                                          std::to_string(kMaxExtends) + " deep");
    }
    auto parsed = read_extended_file(path, read_file, needs, validate);
    if (!parsed) {
        return parsed.error();
    }
    chain.push_back(path);
    auto parent =
        resolve_extends(parsed.value(), read_file, chain, noun, needs, accept_from, validate);
    if (!parent) {
        return parent.error();
    }
    json::Value patch = doc;
    patch.as_object().erase(std::string(key));
    return merge_patch(parent.value(), patch);
}

} // namespace slash::world::detail
