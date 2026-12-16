#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <utility>

// Project history's index of tracked files: what each looked like when the history last saw it,
// kept per machine in the project's state folder and shared by the machine's sessions.
namespace slash::history {

struct IndexedFile {
    std::int64_t modified = 0; // platform::FileStamp::modified when the hash was made
    std::uint64_t size = 0;
    std::string hash; // 64-hex SHA-256 of the file's bytes
};

class FileIndex {
public:
    FileIndex() = default;
    // An empty index that saves to <state_dir>/index.json.
    explicit FileIndex(std::string state_dir) : state_dir_(std::move(state_dir)) {}
    // <state_dir>/index.json; a missing file is an empty index.
    [[nodiscard]] static Result<FileIndex> load(std::string state_dir);
    // Writes the index whole and moves it into place, so readers never see half of it.
    [[nodiscard]] Result<void> save() const;
    // Project-relative path ('/' separators) to what the history last saw.
    [[nodiscard]] std::map<std::string, IndexedFile>& files() noexcept { return files_; }
    [[nodiscard]] const std::map<std::string, IndexedFile>& files() const noexcept {
        return files_;
    }
    [[nodiscard]] const std::string& state_dir() const noexcept { return state_dir_; }
    // <state_dir>/index.json.
    [[nodiscard]] std::string path() const;

private:
    std::string state_dir_;
    std::map<std::string, IndexedFile> files_;
};

} // namespace slash::history
