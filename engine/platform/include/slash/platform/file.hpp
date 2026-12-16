#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Whole-file reads and writes through SDL, which also reaches bundled assets on platforms such as
// Android where files are not plain paths. Neither call needs a Platform to exist.
namespace slash::platform {

[[nodiscard]] Result<std::string> read_file(std::string_view path);

// The last max_bytes bytes of the file (all of it when it is shorter), read without reading the
// rest, as logs that only grow are read from their end.
[[nodiscard]] Result<std::string> read_file_tail(std::string_view path, std::size_t max_bytes);

// The bytes of the file from `offset` to its end, read without reading what comes before, as logs
// that only grow are read on from where they were last read. Empty when the file is no longer
// than offset.
[[nodiscard]] Result<std::string> read_file_from(std::string_view path, std::uint64_t offset);

// Reads path, relative to folder. If there is no such file, the error is NotFound "no such file"
// with the closest file of the same type in folder (outside build/) as a "did you mean" hint, so
// a misspelled path is easy to fix. A path with a reserved_device_name is refused unread.
[[nodiscard]] Result<std::string> read_file_in(std::string_view folder, std::string_view path);

// The first part of a relative path, such as "con" in "prefabs/con.prefab.json", that Windows
// keeps for a device: CON, PRN, AUX, NUL, COM1 to COM9 or LPT1 to LPT9, in any case and with any
// extension. Opening such a file on Windows reaches the device instead and can wait forever for
// console input, so projects refuse these names on every platform. "" if there is none.
[[nodiscard]] std::string_view reserved_device_name(std::string_view path);

// The error for a path with a reserved device name.
[[nodiscard]] Error reserved_device_error(std::string_view path);

// Creates or replaces the file.
[[nodiscard]] Result<void> write_file(std::string_view path, std::string_view contents);

// Adds to the end of the file, creating it if there is none.
[[nodiscard]] Result<void> append_file(std::string_view path, std::string_view contents);

// Creates or replaces the file, which only its owner may read or write on macOS and Linux, as
// rename_file replaces it, so readers never see half of it. For files holding secrets, such as a
// server's token.
[[nodiscard]] Result<void> write_private_file(std::string_view path, std::string_view contents);

// Creates a directory and any missing parents. Succeeds if it already exists.
[[nodiscard]] Result<void> create_directories(std::string_view path);

// True if a file or directory exists at path.
[[nodiscard]] bool exists(std::string_view path);

// Deletes a file or an empty directory. Succeeds if there is nothing at path.
[[nodiscard]] Result<void> remove_file(std::string_view path);

// Moves a file, replacing any file at to, in one step where the system can, so readers see the
// old file or the new one and never half of one.
[[nodiscard]] Result<void> rename_file(std::string_view from, std::string_view to);

// When a file last changed, and its size. Hot reload compares stamps to notice edits.
struct FileStamp {
    std::int64_t modified = 0; // nanoseconds since 1970
    std::uint64_t size = 0;
    bool operator==(const FileStamp&) const = default;
};

// The file's stamp, or nullopt if there is no file at path.
[[nodiscard]] std::optional<FileStamp> file_stamp(std::string_view path);

// When a folder's contents last changed: a file or subfolder added, removed or renamed in it (not
// a change inside one of its files), in nanoseconds since 1970. nullopt if there is no folder at
// path. File systems keep this at their own resolution (down to 2 seconds on FAT), so a change
// within that resolution of the last one can leave it as it was.
[[nodiscard]] std::optional<std::int64_t> folder_modified(std::string_view path);

// What one folder holds directly: its files with their sizes and the names of its subfolders,
// each sorted, with the names that start with '.' left out as list_files leaves them out.
struct FolderListing {
    struct File {
        std::string name;
        std::uint64_t size = 0;
    };
    std::vector<File> files;
    std::vector<std::string> folders;
};

[[nodiscard]] Result<FolderListing> list_folder(std::string_view folder);

// An exclusive lock on a file other processes respect (flock on POSIX, LockFileEx on Windows;
// always granted on the web). Released when destroyed.
class FileLock {
public:
    FileLock() = default;
    ~FileLock();
    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&& other) noexcept;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    [[nodiscard]] bool held() const noexcept;
    void release() noexcept;

private:
    friend Result<FileLock> lock_file(std::string_view path);
    friend Result<std::optional<FileLock>> try_lock_file(std::string_view path);
    explicit FileLock(std::intptr_t handle) noexcept : handle_(handle) {}
    std::intptr_t handle_ = -1;
};

// Waits for the lock, creating the file (and its folder) if missing.
[[nodiscard]] Result<FileLock> lock_file(std::string_view path);

// The lock if no one holds it, else nullopt.
[[nodiscard]] Result<std::optional<FileLock>> try_lock_file(std::string_view path);

// Every file under folder and its subfolders, as paths relative to folder separated by '/',
// sorted. Files and folders whose names start with '.' are skipped, and so is each subfolder for
// which descend, given its relative path such as "build/", returns false.
[[nodiscard]] Result<std::vector<std::string>>
list_files(std::string_view folder,
           const std::function<bool(std::string_view folder)>& descend = nullptr);

// The folder holding the running program's bundled files, ending in a separator: the app
// bundle's Resources folder on macOS and iOS, the executable's folder on Windows and Linux, and
// "/" on the web. Empty if the platform can't tell.
[[nodiscard]] std::string base_path();

// The running program's executable as an absolute path, with symbolic links resolved. Empty where
// the platform can't tell, such as the web, iOS and Android.
[[nodiscard]] std::string executable_path();

} // namespace slash::platform
