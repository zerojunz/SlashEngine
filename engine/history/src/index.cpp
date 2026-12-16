#include "slash/history/index.hpp"

#include "paths.hpp"

#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"

#include <random>
#include <string_view>
#include <utility>

namespace slash::history {
namespace {

std::string random_suffix() {
    std::random_device device;
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::string out;
    const unsigned value = device();
    for (int i = 0; i < 8; ++i) {
        out.push_back(kHex[(value >> (i * 4)) & 0xFU]);
    }
    return out;
}

} // namespace

std::string FileIndex::path() const {
    return detail::join_path(state_dir_, "index.json");
}

Result<FileIndex> FileIndex::load(std::string state_dir) {
    FileIndex index(std::move(state_dir));
    const std::string file = index.path();
    if (!platform::exists(file)) {
        return index;
    }
    auto text = platform::read_file(file);
    if (!text) {
        return text.error();
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        // A half-written or damaged index is rebuilt by the next scan, which finds every file
        // new; keep the history's own copy of those out of the way by starting empty.
        return make_error(ErrorCode::InvalidArgument,
                          "the history's file index is not JSON: " + parsed.error().message);
    }
    const json::Value* files = parsed.value().find("files");
    if (files == nullptr || !files->is_object()) {
        return index;
    }
    for (const auto& [name, entry] : files->as_object()) {
        const json::Value* modified = entry.find("modified");
        const json::Value* size = entry.find("size");
        const json::Value* hash = entry.find("hash");
        if (modified == nullptr || !modified->is_int() || size == nullptr || !size->is_int() ||
            hash == nullptr || !hash->is_string()) {
            continue;
        }
        index.files_[name] = {modified->as_int(), static_cast<std::uint64_t>(size->as_int()),
                              hash->as_string()};
    }
    return index;
}

Result<void> FileIndex::save() const {
    json::Object files;
    for (const auto& [name, entry] : files_) {
        json::Object item;
        item["modified"] = entry.modified;
        item["size"] = static_cast<std::int64_t>(entry.size);
        item["hash"] = entry.hash;
        files[name] = json::Value(std::move(item));
    }
    json::Object root;
    root["files"] = json::Value(std::move(files));
    if (auto made = platform::create_directories(state_dir_); !made) {
        return made.error();
    }
    const std::string file = path();
    const std::string temporary = detail::join_path(state_dir_, ".tmp-" + random_suffix());
    if (auto written = platform::write_file(
            temporary, json::write(json::Value(std::move(root)), json::Style::Compact));
        !written) {
        (void)platform::remove_file(temporary);
        return written.error();
    }
    auto moved = platform::rename_file(temporary, file);
    if (!moved) {
        (void)platform::remove_file(temporary);
        return moved;
    }
    return {};
}

} // namespace slash::history
