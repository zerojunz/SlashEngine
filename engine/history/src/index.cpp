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

bool FileIndex::set(const std::string& path, const platform::FileStamp& stamp, std::string hash,
                    std::optional<std::int64_t> clock) {
    IndexedFile entry{stamp.modified, stamp.size, std::move(hash)};
    if (!clock || stamp.modified >= *clock) {
        entry.modified = 0;
        entry.size = 0;
    }
    IndexedFile& slot = files_[path];
    if (slot == entry) {
        return false;
    }
    slot = std::move(entry);
    return true;
}

std::optional<std::int64_t> FileIndex::clock() const {
    if (!platform::create_directories(state_dir_)) {
        return std::nullopt;
    }
    const std::string probe = detail::join_path(state_dir_, ".tmp-clock-" + random_suffix());
    if (!platform::write_file(probe, "")) {
        (void)platform::remove_file(probe);
        return std::nullopt;
    }
    const auto stamp = platform::file_stamp(probe);
    (void)platform::remove_file(probe);
    if (!stamp) {
        return std::nullopt;
    }
    return stamp->modified;
}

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
        // The recorder makes a damaged index again from the files as they are.
        return make_error(ErrorCode::InvalidArgument,
                          "the history's file index is not JSON: " + parsed.error().message);
    }
    // An index that parses but isn't one is as damaged as one that doesn't: read as empty, it
    // would make every file look new.
    const json::Value* files = parsed.value().is_object() ? parsed.value().find("files") : nullptr;
    if (files == nullptr || !files->is_object()) {
        return make_error(ErrorCode::InvalidArgument,
                          "the history's file index has no \"files\" object");
    }
    for (const auto& [name, entry] : files->as_object()) {
        const json::Value* modified = entry.is_object() ? entry.find("modified") : nullptr;
        const json::Value* size = entry.is_object() ? entry.find("size") : nullptr;
        const json::Value* hash = entry.is_object() ? entry.find("hash") : nullptr;
        if (modified == nullptr || !modified->is_int() || size == nullptr || !size->is_int() ||
            size->as_int() < 0 || hash == nullptr || !hash->is_string()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the history's file index has a bad entry for " + name);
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
