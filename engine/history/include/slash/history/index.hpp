#pragma once

#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace slash::history {

struct IndexedFile {
    std::int64_t modified = 0;
    std::uint64_t size = 0;
    std::string hash;
    bool operator==(const IndexedFile&) const = default;
};

class FileIndex {
public:
    FileIndex() = default;
    explicit FileIndex(std::string state_dir) : state_dir_(std::move(state_dir)) {}
    [[nodiscard]] static Result<FileIndex> load(std::string state_dir);
    [[nodiscard]] Result<void> save() const;
    [[nodiscard]] std::map<std::string, IndexedFile>& files() noexcept { return files_; }
    [[nodiscard]] const std::map<std::string, IndexedFile>& files() const noexcept {
        return files_;
    }
    bool set(const std::string& path, const platform::FileStamp& stamp, std::string hash,
             std::optional<std::int64_t> clock);
    [[nodiscard]] std::optional<std::int64_t> clock() const;
    [[nodiscard]] const std::string& state_dir() const noexcept { return state_dir_; }
    [[nodiscard]] std::string path() const;

private:
    std::string state_dir_;
    std::map<std::string, IndexedFile> files_;
};

}
