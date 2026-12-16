#pragma once

#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

// Project history's index of tracked files: what each looked like when the history last saw it,
// kept per machine in the project's state folder and shared by the machine's sessions.
namespace slash::history {

struct IndexedFile {
    std::int64_t modified = 0; // platform::FileStamp::modified when the hash was made; 0 for none
    std::uint64_t size = 0;
    std::string hash; // 64-hex SHA-256 of the file's bytes
    bool operator==(const IndexedFile&) const = default;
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
    // Records what path looked like: its stamp, and the hash of bytes read after `clock` was
    // taken. File times are coarse (Windows keeps them to its timer's tick of about 16 ms, Linux
    // to its own), so a write later in the tick a file was last written in leaves its stamp as
    // it was: a file written at or after `clock`, or with no clock, keeps its hash but no stamp,
    // and the next scan reads it again. Returns whether the entry changed.
    bool set(const std::string& path, const platform::FileStamp& stamp, std::string hash,
             std::optional<std::int64_t> clock);
    // The file system's time now: the modified time of a file made in the state folder and
    // removed again, or nullopt when none can be made there. Take it before reading the files
    // whose stamps go to set().
    [[nodiscard]] std::optional<std::int64_t> clock() const;
    [[nodiscard]] const std::string& state_dir() const noexcept { return state_dir_; }
    // <state_dir>/index.json.
    [[nodiscard]] std::string path() const;

private:
    std::string state_dir_;
    std::map<std::string, IndexedFile> files_;
};

} // namespace slash::history
