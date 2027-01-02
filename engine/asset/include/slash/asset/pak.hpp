#pragma once

#include "slash/asset/assets.hpp"
#include "slash/asset/guid.hpp"
#include "slash/core/result.hpp"
#include "slash/platform/file.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {

inline constexpr std::uint32_t kPakFormatVersion = 1;

enum class PakCompression : std::uint8_t {
    None = 0,
    Zstd = 1,
};

struct PakEntry {
    Guid guid;
    std::string path;
    std::uint64_t data_offset = 0;
    std::uint64_t raw_size = 0;
    std::uint64_t stored_size = 0;
    PakCompression compression = PakCompression::None;
    std::array<std::uint8_t, 32> sha256{};
};

struct PakOpenOptions {
    bool verify_hashes = true;
    std::string signing_key;
    bool require_signature = false;
};

struct PakEntryOptions {
    PakCompression compression = PakCompression::Zstd;
    int zstd_level = 3;
    std::optional<Guid> guid;
};

class PakWriter {
public:
    using EntryOptions = PakEntryOptions;

    Result<void> add_bytes(std::string_view path, std::string_view data, EntryOptions options = {});
    Result<void> add_file(std::string_view path, std::string_view disk_path,
                          EntryOptions options = {});

    [[nodiscard]] std::size_t entry_count() const noexcept { return staged_.size(); }

    [[nodiscard]] Result<std::string> finish_to_bytes(std::string_view signing_key = {}) const;
    Result<void> write_to_file(std::string_view file_path, std::string_view signing_key = {}) const;

private:
    struct StagedEntry {
        Guid guid;
        std::string path;
        std::string raw_data;
        PakCompression compression = PakCompression::Zstd;
        int zstd_level = 3;
    };

    std::map<std::string, StagedEntry, std::less<>> staged_;
};

class PakReader : public std::enable_shared_from_this<PakReader> {
public:
    [[nodiscard]] static Result<std::shared_ptr<PakReader>> open_file(std::string_view file_path,
                                                                      PakOpenOptions options = {});
    [[nodiscard]] static Result<std::shared_ptr<PakReader>> open_bytes(std::string bytes,
                                                                       PakOpenOptions options = {});

    [[nodiscard]] bool contains(std::string_view path) const;
    [[nodiscard]] std::optional<PakEntry> find(std::string_view path) const;
    [[nodiscard]] std::optional<PakEntry> find_by_guid(const Guid& guid) const;
    [[nodiscard]] const std::vector<PakEntry>& entries() const noexcept { return entries_; }
    [[nodiscard]] bool is_signed() const noexcept { return signed_; }
    [[nodiscard]] std::size_t archive_bytes() const noexcept { return archive_bytes_; }

    [[nodiscard]] Result<std::string> read(std::string_view path) const;
    [[nodiscard]] Result<std::string> read_by_guid(const Guid& guid) const;
    [[nodiscard]] Result<std::unique_ptr<platform::ReadStream>>
    open_stream(std::string_view path) const;
    [[nodiscard]] std::optional<platform::FileStamp> stamp(std::string_view path) const;

    [[nodiscard]] FileSource file_source() const;

private:
    PakReader() = default;

    Result<void> parse_archive(const PakOpenOptions& options);
    Result<std::string> read_raw_slice(std::uint64_t offset, std::size_t length) const;
    Result<std::string> read_entry(const PakEntry& entry) const;

    std::string file_path_;
    std::shared_ptr<const std::string> memory_bytes_;
    mutable std::mutex file_mutex_;
    mutable platform::ReadStream file_stream_;
    std::size_t archive_bytes_ = 0;
    std::int64_t archive_modified_ = 0;
    bool verify_hashes_ = true;
    bool signed_ = false;
    std::vector<PakEntry> entries_;
    std::map<std::string, std::size_t, std::less<>> by_path_;
    std::map<Guid, std::size_t> by_guid_;
};

[[nodiscard]] FileSource pak_source(std::shared_ptr<const PakReader> reader);

}
