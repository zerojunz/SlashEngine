#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::platform {

[[nodiscard]] Result<std::string> read_file(std::string_view path);

[[nodiscard]] Result<std::string> read_file_tail(std::string_view path, std::size_t max_bytes);

[[nodiscard]] Result<std::string> read_file_from(std::string_view path, std::uint64_t offset);

class ReadStream {
public:
    enum class SeekOrigin : std::uint8_t { Start, Current, End };

    ReadStream() = default;
    ~ReadStream();
    ReadStream(ReadStream&& other) noexcept;
    ReadStream& operator=(ReadStream&& other) noexcept;
    ReadStream(const ReadStream&) = delete;
    ReadStream& operator=(const ReadStream&) = delete;

    [[nodiscard]] static Result<ReadStream> open(std::string_view path);
    [[nodiscard]] static Result<ReadStream> open_memory(std::string bytes);
    struct CustomCallbacks {
        std::function<std::size_t(std::uint64_t pos, std::span<std::byte> out, bool& out_error)>
            read;
    };
    [[nodiscard]] static Result<ReadStream> open_custom(std::int64_t size,
                                                        CustomCallbacks callbacks);

    [[nodiscard]] bool is_open() const noexcept { return stream_ != nullptr; }
    [[nodiscard]] std::size_t read(std::span<std::byte> out);
    [[nodiscard]] bool seek(std::int64_t offset, SeekOrigin origin);
    [[nodiscard]] std::int64_t tell() const;
    [[nodiscard]] std::int64_t size() const noexcept { return size_; }
    [[nodiscard]] bool eof() const;
    [[nodiscard]] bool ok() const;
    void close() noexcept;

private:
    explicit ReadStream(void* stream, std::int64_t size,
                        std::unique_ptr<std::string> owned = nullptr) noexcept
        : stream_(stream), size_(size), owned_(std::move(owned)) {}

    void* stream_ = nullptr;
    std::int64_t size_ = -1;
    std::int64_t pos_ = 0;
    bool eof_ = false;
    std::unique_ptr<std::string> owned_;
};

[[nodiscard]] Result<std::string> read_file_in(std::string_view folder, std::string_view path);

[[nodiscard]] std::string_view reserved_device_name(std::string_view path);

[[nodiscard]] Error reserved_device_error(std::string_view path);

[[nodiscard]] Result<void> write_file(std::string_view path, std::string_view contents);

[[nodiscard]] Result<void> append_file(std::string_view path, std::string_view contents);

[[nodiscard]] Result<void> write_private_file(std::string_view path, std::string_view contents);

[[nodiscard]] Result<void> create_directories(std::string_view path);

[[nodiscard]] bool exists(std::string_view path);

[[nodiscard]] Result<void> remove_file(std::string_view path);

[[nodiscard]] Result<void> rename_file(std::string_view from, std::string_view to);

struct FileStamp {
    std::int64_t modified = 0;
    std::uint64_t size = 0;
    bool operator==(const FileStamp&) const = default;
};

[[nodiscard]] std::optional<FileStamp> file_stamp(std::string_view path);

[[nodiscard]] std::optional<std::int64_t> folder_modified(std::string_view path);

struct FolderListing {
    struct File {
        std::string name;
        std::uint64_t size = 0;
    };
    std::vector<File> files;
    std::vector<std::string> folders;
};

[[nodiscard]] Result<FolderListing> list_folder(std::string_view folder);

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

[[nodiscard]] Result<FileLock> lock_file(std::string_view path);

[[nodiscard]] Result<std::optional<FileLock>> try_lock_file(std::string_view path);

[[nodiscard]] Result<std::vector<std::string>>
list_files(std::string_view folder,
           const std::function<bool(std::string_view folder)>& descend = nullptr);

[[nodiscard]] std::string base_path();

[[nodiscard]] std::string executable_path();

}
