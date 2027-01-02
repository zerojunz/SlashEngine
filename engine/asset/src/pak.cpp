#include "slash/asset/pak.hpp"

#include "slash/core/sha256.hpp"
#include "slash/core/text.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>
#include <zstd.h>

namespace slash::asset {

namespace {

constexpr std::array<char, 4> kPakMagic{'S', 'L', 'P', 'K'};
constexpr std::uint32_t kFlagCompressedToc = 1U << 0;
constexpr std::uint32_t kFlagSigned = 1U << 1;
constexpr std::size_t kHeaderSize = 72;
constexpr std::size_t kDigestSize = 32;
constexpr std::size_t kMinTocEntrySize = 81;
constexpr std::size_t kMaxTocRawBytes = std::size_t{128} * 1024U * 1024U;
constexpr std::size_t kMaxEntryRawBytes = std::size_t{1024} * 1024U * 1024U;

void append_u32(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFU));
    out.push_back(static_cast<char>((v >> 8) & 0xFFU));
    out.push_back(static_cast<char>((v >> 16) & 0xFFU));
    out.push_back(static_cast<char>((v >> 24) & 0xFFU));
}

void append_u64(std::string& out, std::uint64_t v) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<char>((v >> shift) & 0xFFU));
    }
}

std::uint32_t read_u32(const unsigned char* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t read_u64(const unsigned char* p) noexcept {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < 8U; ++i) {
        v |= static_cast<std::uint64_t>(p[i]) << (8U * i);
    }
    return v;
}

std::uint8_t hex_val(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return static_cast<std::uint8_t>(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return static_cast<std::uint8_t>(10 + (c - 'a'));
    }
    if (c >= 'A' && c <= 'F') {
        return static_cast<std::uint8_t>(10 + (c - 'A'));
    }
    return 0;
}

std::array<std::uint8_t, 32> sha256_bytes(std::string_view data) {
    const std::string hex = sha256_hex(data);
    std::array<std::uint8_t, 32> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const unsigned hi = hex_val(hex[2 * i]);
        const unsigned lo = hex_val(hex[(2 * i) + 1]);
        out[i] = static_cast<std::uint8_t>((hi << 4U) | lo);
    }
    return out;
}

std::array<std::uint8_t, 32> hmac_sha256(std::string_view key, std::string_view part_a,
                                         std::string_view part_b) {
    std::array<std::uint8_t, 64> block_key{};
    if (key.size() > block_key.size()) {
        const auto hashed = sha256_bytes(key);
        std::ranges::copy(hashed, block_key.begin());
    } else {
        for (std::size_t i = 0; i < key.size(); ++i) {
            block_key[i] = static_cast<std::uint8_t>(static_cast<unsigned char>(key[i]));
        }
    }

    std::string ipad(64, '\0');
    std::string opad(64, '\0');
    for (std::size_t i = 0; i < 64; ++i) {
        ipad[i] = static_cast<char>(block_key[i] ^ 0x36U);
        opad[i] = static_cast<char>(block_key[i] ^ 0x5CU);
    }

    Sha256 inner;
    inner.update(ipad);
    inner.update(part_a);
    inner.update(part_b);
    const std::string inner_hex = inner.hex();
    std::string inner_raw(32, '\0');
    for (std::size_t i = 0; i < 32; ++i) {
        const unsigned hi = hex_val(inner_hex[2 * i]);
        const unsigned lo = hex_val(inner_hex[(2 * i) + 1]);
        inner_raw[i] = static_cast<char>((hi << 4U) | lo);
    }

    Sha256 outer;
    outer.update(opad);
    outer.update(inner_raw);
    const std::string outer_hex = outer.hex();
    std::array<std::uint8_t, 32> mac{};
    for (std::size_t i = 0; i < 32; ++i) {
        const unsigned hi = hex_val(outer_hex[2 * i]);
        const unsigned lo = hex_val(outer_hex[(2 * i) + 1]);
        mac[i] = static_cast<std::uint8_t>((hi << 4U) | lo);
    }
    return mac;
}

bool constant_time_equal(const std::array<std::uint8_t, 32>& a,
                         const std::array<std::uint8_t, 32>& b) noexcept {
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<std::uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

Result<std::string> zstd_compress(std::string_view input, int level) {
    const std::size_t bound = ZSTD_compressBound(input.size());
    std::string out(bound, '\0');
    const std::size_t written =
        ZSTD_compress(out.data(), out.size(), input.data(), input.size(), std::clamp(level, 1, 19));
    if (ZSTD_isError(written) != 0) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("zstd compression failed: ") + ZSTD_getErrorName(written));
    }
    out.resize(written);
    return out;
}

Result<std::string> zstd_decompress(std::string_view input, std::size_t expected_raw_size) {
    if (expected_raw_size == 0) {
        if (input.empty()) {
            return std::string{};
        }
        char dummy = 0;
        const std::size_t decoded = ZSTD_decompress(&dummy, 0, input.data(), input.size());
        if (ZSTD_isError(decoded) != 0 || decoded != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "invalid zstd payload for empty archive entry");
        }
        return std::string{};
    }
    std::string out(expected_raw_size, '\0');
    const std::size_t decoded = ZSTD_decompress(out.data(), out.size(), input.data(), input.size());
    if (ZSTD_isError(decoded) != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string("zstd decompression failed: ") + ZSTD_getErrorName(decoded));
    }
    if (decoded != expected_raw_size) {
        return make_error(ErrorCode::InvalidArgument,
                          "zstd decompressed size does not match archive header");
    }
    return out;
}

}

Result<void> PakWriter::add_bytes(std::string_view path, std::string_view data,
                                  EntryOptions options) {
    if (!is_project_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "pak entry paths must be relative project paths; got " + quoted(path));
    }
    if (data.size() > kMaxEntryRawBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "pak entry exceeds maximum supported size: " + quoted(path));
    }
    const Guid guid = options.guid.value_or(Guid::from_path(path));
    if (guid.is_zero()) {
        return make_error(ErrorCode::InvalidArgument, "pak entry GUID cannot be all zeros");
    }
    for (const auto& [existing_path, existing_entry] : staged_) {
        if (existing_path != path && existing_entry.guid == guid) {
            return make_error(ErrorCode::Conflict, "pak entry GUID " + guid.to_string() +
                                                       " is already used by " +
                                                       quoted(existing_path));
        }
    }
    const std::string owned_path(path);
    staged_[owned_path] = StagedEntry{
        .guid = guid,
        .path = owned_path,
        .raw_data = std::string(data),
        .compression = options.compression,
        .zstd_level = options.zstd_level,
    };
    return {};
}

Result<void> PakWriter::add_file(std::string_view path, std::string_view disk_path,
                                 EntryOptions options) {
    auto bytes = platform::read_file(disk_path);
    if (!bytes) {
        return bytes.error();
    }
    return add_bytes(path, bytes.value(), options);
}

Result<std::string> PakWriter::finish_to_bytes(std::string_view signing_key) const {
    std::string out;
    out.resize(kHeaderSize, '\0');

    std::vector<PakEntry> entries;
    entries.reserve(staged_.size());
    for (const auto& [path, item] : staged_) {
        PakEntry entry;
        entry.guid = item.guid;
        entry.path = item.path;
        entry.data_offset = static_cast<std::uint64_t>(out.size());
        entry.raw_size = static_cast<std::uint64_t>(item.raw_data.size());
        entry.sha256 = sha256_bytes(item.raw_data);

        if (item.compression == PakCompression::Zstd && !item.raw_data.empty()) {
            auto compressed = zstd_compress(item.raw_data, item.zstd_level);
            if (!compressed) {
                return compressed.error();
            }
            if (compressed.value().size() < item.raw_data.size()) {
                entry.compression = PakCompression::Zstd;
                entry.stored_size = static_cast<std::uint64_t>(compressed.value().size());
                out.append(compressed.value());
            } else {
                entry.compression = PakCompression::None;
                entry.stored_size = entry.raw_size;
                out.append(item.raw_data);
            }
        } else {
            entry.compression = PakCompression::None;
            entry.stored_size = entry.raw_size;
            out.append(item.raw_data);
        }
        entries.push_back(std::move(entry));
    }

    std::string toc_raw;
    for (const PakEntry& entry : entries) {
        toc_raw.append(reinterpret_cast<const char*>(entry.guid.bytes.data()),
                       entry.guid.bytes.size());
        append_u32(toc_raw, static_cast<std::uint32_t>(entry.path.size()));
        toc_raw.append(entry.path);
        append_u64(toc_raw, entry.data_offset);
        append_u64(toc_raw, entry.raw_size);
        append_u64(toc_raw, entry.stored_size);
        toc_raw.push_back(static_cast<char>(entry.compression));
        toc_raw.append(3, '\0');
        toc_raw.append(reinterpret_cast<const char*>(entry.sha256.data()), entry.sha256.size());
    }

    std::uint32_t flags = 0;
    std::string toc_stored = toc_raw;
    if (!toc_raw.empty()) {
        auto compressed_toc = zstd_compress(toc_raw, 3);
        if (!compressed_toc) {
            return compressed_toc.error();
        }
        if (compressed_toc.value().size() < toc_raw.size()) {
            flags |= kFlagCompressedToc;
            toc_stored = std::move(compressed_toc).value();
        }
    }
    if (!signing_key.empty()) {
        flags |= kFlagSigned;
    }

    const auto toc_offset = static_cast<std::uint64_t>(out.size());
    const auto toc_digest = sha256_bytes(toc_raw);

    std::string header;
    header.reserve(kHeaderSize);
    header.append(kPakMagic.data(), kPakMagic.size());
    append_u32(header, kPakFormatVersion);
    append_u32(header, flags);
    append_u32(header, static_cast<std::uint32_t>(entries.size()));
    append_u64(header, toc_offset);
    append_u64(header, static_cast<std::uint64_t>(toc_stored.size()));
    append_u64(header, static_cast<std::uint64_t>(toc_raw.size()));
    header.append(reinterpret_cast<const char*>(toc_digest.data()), toc_digest.size());

    std::memcpy(out.data(), header.data(), kHeaderSize);
    out.append(toc_stored);

    if (!signing_key.empty()) {
        const auto sig = hmac_sha256(signing_key, header, toc_stored);
        out.append(reinterpret_cast<const char*>(sig.data()), sig.size());
    }
    return out;
}

Result<void> PakWriter::write_to_file(std::string_view file_path,
                                      std::string_view signing_key) const {
    auto bytes = finish_to_bytes(signing_key);
    if (!bytes) {
        return bytes.error();
    }
    return platform::write_file(file_path, bytes.value());
}

Result<std::shared_ptr<PakReader>> PakReader::open_file(std::string_view file_path,
                                                        const PakOpenOptions& options) {
    auto stream = platform::ReadStream::open(file_path);
    if (!stream) {
        return stream.error();
    }
    const std::int64_t size = stream.value().size();
    if (size < static_cast<std::int64_t>(kHeaderSize)) {
        return make_error(ErrorCode::InvalidArgument,
                          "pak archive " + quoted(file_path) + " is truncated");
    }
    if (static_cast<std::uint64_t>(size) > std::numeric_limits<std::size_t>::max()) {
        return make_error(ErrorCode::InvalidArgument,
                          "pak archive " + quoted(file_path) + " exceeds addressable size");
    }
    auto reader = std::shared_ptr<PakReader>(new PakReader());
    reader->file_path_ = std::string(file_path);
    reader->file_stream_ = std::move(stream).value();
    reader->archive_bytes_ = static_cast<std::size_t>(size);
    if (const auto st = platform::file_stamp(file_path); st) {
        reader->archive_modified_ = st->modified;
    }
    const auto parsed = reader->parse_archive(options);
    if (!parsed) {
        return parsed.error();
    }
    return reader;
}

Result<std::shared_ptr<PakReader>> PakReader::open_bytes(std::string bytes,
                                                         const PakOpenOptions& options) {
    if (bytes.size() < kHeaderSize) {
        return make_error(ErrorCode::InvalidArgument, "pak archive buffer is truncated");
    }
    auto reader = std::shared_ptr<PakReader>(new PakReader());
    reader->archive_bytes_ = bytes.size();
    reader->memory_bytes_ = std::make_shared<const std::string>(std::move(bytes));
    const auto parsed = reader->parse_archive(options);
    if (!parsed) {
        return parsed.error();
    }
    return reader;
}

Result<std::string> PakReader::read_raw_slice(std::uint64_t offset, std::size_t length) const {
    if (offset > archive_bytes_ || length > archive_bytes_ - offset) {
        return make_error(ErrorCode::InvalidArgument, "pak slice exceeds archive bounds");
    }
    if (length == 0) {
        return std::string{};
    }
    if (memory_bytes_ != nullptr) {
        return memory_bytes_->substr(static_cast<std::size_t>(offset), length);
    }
    const std::scoped_lock lock(file_mutex_);
    if (!file_stream_.seek(static_cast<std::int64_t>(offset),
                           platform::ReadStream::SeekOrigin::Start)) {
        return make_error(ErrorCode::PlatformFailure, "could not seek in pak archive");
    }
    std::string out(length, '\0');
    std::size_t done = 0;
    while (done < length) {
        const std::size_t got = file_stream_.read(
            std::span<std::byte>(reinterpret_cast<std::byte*>(out.data() + done), length - done));
        if (got == 0) {
            return make_error(ErrorCode::PlatformFailure, "unexpected end of pak archive");
        }
        done += got;
    }
    return out;
}

Result<void> PakReader::parse_archive(const PakOpenOptions& options) {
    verify_hashes_ = options.verify_hashes;

    auto header_bytes = read_raw_slice(0, kHeaderSize);
    if (!header_bytes) {
        return header_bytes.error();
    }
    const auto* h = reinterpret_cast<const unsigned char*>(header_bytes.value().data());
    if (std::memcmp(h, kPakMagic.data(), kPakMagic.size()) != 0) {
        return make_error(ErrorCode::InvalidArgument, "invalid pak archive magic");
    }
    const std::uint32_t version = read_u32(h + 4);
    if (version != kPakFormatVersion) {
        return make_error(ErrorCode::InvalidArgument,
                          "unsupported pak archive version " + std::to_string(version));
    }
    const std::uint32_t flags = read_u32(h + 8);
    if ((flags & ~(kFlagCompressedToc | kFlagSigned)) != 0U) {
        return make_error(ErrorCode::InvalidArgument, "pak archive has unknown header flags");
    }
    const std::uint32_t entry_count = read_u32(h + 12);
    const std::uint64_t toc_offset = read_u64(h + 16);
    const std::uint64_t toc_stored_size = read_u64(h + 24);
    const std::uint64_t toc_raw_size = read_u64(h + 32);
    std::array<std::uint8_t, 32> expected_toc_sha{};
    std::memcpy(expected_toc_sha.data(), h + 40, expected_toc_sha.size());

    signed_ = (flags & kFlagSigned) != 0U;
    if ((options.require_signature || !options.signing_key.empty()) && !signed_) {
        return make_error(ErrorCode::PermissionDenied, "pak archive is unsigned");
    }
    if (toc_offset < kHeaderSize || toc_offset > archive_bytes_ ||
        toc_stored_size > archive_bytes_ - toc_offset || toc_raw_size > kMaxTocRawBytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "pak archive table of contents is out of bounds");
    }

    auto toc_stored = read_raw_slice(toc_offset, static_cast<std::size_t>(toc_stored_size));
    if (!toc_stored) {
        return toc_stored.error();
    }

    const std::uint64_t toc_end = toc_offset + toc_stored_size;
    if (signed_) {
        if (toc_end > archive_bytes_ || archive_bytes_ - toc_end != kDigestSize) {
            return make_error(ErrorCode::InvalidArgument,
                              "pak archive signature trailer is invalid");
        }
        if (!options.signing_key.empty()) {
            auto sig_bytes = read_raw_slice(toc_end, kDigestSize);
            if (!sig_bytes) {
                return sig_bytes.error();
            }
            std::array<std::uint8_t, 32> stored_sig{};
            std::memcpy(stored_sig.data(), sig_bytes.value().data(), stored_sig.size());
            const auto expected_sig =
                hmac_sha256(options.signing_key, header_bytes.value(), toc_stored.value());
            if (!constant_time_equal(stored_sig, expected_sig)) {
                return make_error(ErrorCode::PermissionDenied,
                                  "pak archive signature verification failed");
            }
        } else if (options.require_signature) {
            return make_error(ErrorCode::InvalidArgument,
                              "require_signature set without a signing_key");
        }
    } else if (toc_end != archive_bytes_) {
        return make_error(ErrorCode::InvalidArgument, "pak archive has unexpected trailing bytes");
    }

    std::string toc_raw;
    if ((flags & kFlagCompressedToc) != 0U) {
        auto decoded = zstd_decompress(toc_stored.value(), static_cast<std::size_t>(toc_raw_size));
        if (!decoded) {
            return decoded.error();
        }
        toc_raw = std::move(decoded).value();
    } else {
        if (toc_stored_size != toc_raw_size) {
            return make_error(ErrorCode::InvalidArgument, "uncompressed pak TOC size mismatch");
        }
        toc_raw = std::move(toc_stored).value();
    }

    if (verify_hashes_) {
        const auto actual_toc_sha = sha256_bytes(toc_raw);
        if (!constant_time_equal(actual_toc_sha, expected_toc_sha)) {
            return make_error(ErrorCode::InvalidArgument, "pak archive TOC checksum mismatch");
        }
    }

    if (static_cast<std::size_t>(entry_count) > toc_raw.size() / kMinTocEntrySize) {
        return make_error(ErrorCode::InvalidArgument,
                          "pak archive entry count exceeds table of contents size");
    }

    entries_.clear();
    by_path_.clear();
    by_guid_.clear();
    entries_.reserve(entry_count);

    const auto* cursor = reinterpret_cast<const unsigned char*>(toc_raw.data());
    const unsigned char* const end = cursor + toc_raw.size();
    for (std::uint32_t i = 0; i < entry_count; ++i) {
        if (static_cast<std::size_t>(end - cursor) < 20U) {
            return make_error(ErrorCode::InvalidArgument, "truncated pak TOC entry header");
        }
        PakEntry entry;
        std::memcpy(entry.guid.bytes.data(), cursor, entry.guid.bytes.size());
        cursor += 16;
        const std::uint32_t path_len = read_u32(cursor);
        cursor += 4;
        const auto remaining = static_cast<std::size_t>(end - cursor);
        if (remaining < 60U || static_cast<std::size_t>(path_len) > remaining - 60U) {
            return make_error(ErrorCode::InvalidArgument, "truncated pak TOC entry payload");
        }
        entry.path.assign(reinterpret_cast<const char*>(cursor), path_len);
        cursor += path_len;
        if (!is_project_path(entry.path)) {
            return make_error(ErrorCode::InvalidArgument,
                              "pak archive contains invalid entry path " + quoted(entry.path));
        }
        entry.data_offset = read_u64(cursor);
        cursor += 8;
        entry.raw_size = read_u64(cursor);
        cursor += 8;
        entry.stored_size = read_u64(cursor);
        cursor += 8;
        const std::uint8_t codec = cursor[0];
        cursor += 4;
        if (codec != static_cast<std::uint8_t>(PakCompression::None) &&
            codec != static_cast<std::uint8_t>(PakCompression::Zstd)) {
            return make_error(ErrorCode::InvalidArgument, "unknown pak entry compression codec");
        }
        entry.compression = static_cast<PakCompression>(codec);
        std::memcpy(entry.sha256.data(), cursor, entry.sha256.size());
        cursor += 32;

        if (entry.raw_size > kMaxEntryRawBytes || entry.data_offset < kHeaderSize ||
            entry.data_offset > toc_offset || entry.stored_size > toc_offset - entry.data_offset) {
            return make_error(ErrorCode::InvalidArgument,
                              "pak entry payload is out of bounds: " + quoted(entry.path));
        }
        if (entry.compression == PakCompression::None && entry.stored_size != entry.raw_size) {
            return make_error(ErrorCode::InvalidArgument,
                              "uncompressed pak entry size mismatch: " + quoted(entry.path));
        }

        const std::size_t idx = entries_.size();
        if (!by_path_.emplace(entry.path, idx).second) {
            return make_error(ErrorCode::InvalidArgument,
                              "duplicate path in pak archive: " + quoted(entry.path));
        }
        if (!entry.guid.is_zero() && !by_guid_.emplace(entry.guid, idx).second) {
            return make_error(ErrorCode::InvalidArgument,
                              "duplicate GUID in pak archive: " + entry.guid.to_string());
        }
        entries_.push_back(std::move(entry));
    }
    if (cursor != end) {
        return make_error(ErrorCode::InvalidArgument, "trailing bytes in pak archive TOC");
    }
    return {};
}

bool PakReader::contains(std::string_view path) const {
    return by_path_.contains(path);
}

std::optional<PakEntry> PakReader::find(std::string_view path) const {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return std::nullopt;
    }
    return entries_[it->second];
}

std::optional<PakEntry> PakReader::find_by_guid(const Guid& guid) const {
    const auto it = by_guid_.find(guid);
    if (it == by_guid_.end()) {
        return std::nullopt;
    }
    return entries_[it->second];
}

Result<std::string> PakReader::read_entry(const PakEntry& entry) const {
    auto stored = read_raw_slice(entry.data_offset, static_cast<std::size_t>(entry.stored_size));
    if (!stored) {
        return stored.error();
    }
    std::string raw;
    if (entry.compression == PakCompression::Zstd) {
        auto decoded = zstd_decompress(stored.value(), static_cast<std::size_t>(entry.raw_size));
        if (!decoded) {
            return decoded.error();
        }
        raw = std::move(decoded).value();
    } else {
        raw = std::move(stored).value();
    }
    if (verify_hashes_) {
        const auto actual = sha256_bytes(raw);
        if (!constant_time_equal(actual, entry.sha256)) {
            return make_error(ErrorCode::InvalidArgument,
                              "pak entry checksum mismatch: " + quoted(entry.path));
        }
    }
    return raw;
}

Result<std::string> PakReader::read(std::string_view path) const {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return make_error(ErrorCode::NotFound, "entry not found in pak: " + quoted(path));
    }
    return read_entry(entries_[it->second]);
}

Result<std::string> PakReader::read_by_guid(const Guid& guid) const {
    const auto it = by_guid_.find(guid);
    if (it == by_guid_.end()) {
        return make_error(ErrorCode::NotFound, "GUID not found in pak: " + guid.to_string());
    }
    return read_entry(entries_[it->second]);
}

Result<std::unique_ptr<platform::ReadStream>> PakReader::open_stream(std::string_view path) const {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return make_error(ErrorCode::NotFound, "entry not found in pak: " + quoted(path));
    }
    const PakEntry& entry = entries_[it->second];
    if (entry.compression == PakCompression::None && !verify_hashes_) {
        std::shared_ptr<const PakReader> self = shared_from_this();
        const std::uint64_t base_offset = entry.data_offset;
        const std::uint64_t entry_size = entry.raw_size;
        auto stream = platform::ReadStream::open_custom(
            static_cast<std::int64_t>(entry_size),
            platform::ReadStream::CustomCallbacks{
                .read = [self = std::move(self), base_offset,
                         entry_size](std::uint64_t pos, std::span<std::byte> out,
                                     bool& out_error) -> std::size_t {
                    if (pos >= entry_size || out.empty()) {
                        return 0;
                    }
                    const std::size_t want = static_cast<std::size_t>(
                        std::min<std::uint64_t>(out.size(), entry_size - pos));
                    auto slice = self->read_raw_slice(base_offset + pos, want);
                    if (!slice) {
                        out_error = true;
                        return 0;
                    }
                    std::memcpy(out.data(), slice.value().data(), slice.value().size());
                    return slice.value().size();
                },
            });
        if (!stream) {
            return stream.error();
        }
        return std::make_unique<platform::ReadStream>(std::move(stream).value());
    }
    auto data = read_entry(entry);
    if (!data) {
        return data.error();
    }
    auto stream = platform::ReadStream::open_memory(std::move(data).value());
    if (!stream) {
        return stream.error();
    }
    return std::make_unique<platform::ReadStream>(std::move(stream).value());
}

std::optional<platform::FileStamp> PakReader::stamp(std::string_view path) const {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return std::nullopt;
    }
    return platform::FileStamp{
        .modified = archive_modified_,
        .size = entries_[it->second].raw_size,
    };
}

FileSource PakReader::file_source() const {
    return pak_source(shared_from_this());
}

FileSource pak_source(const std::shared_ptr<const PakReader>& reader) {
    const std::size_t bytes = reader != nullptr ? reader->archive_bytes() : 0;
    return FileSource{
        .read = [reader](std::string_view path) -> Result<std::string> {
            if (reader == nullptr) {
                return make_error(ErrorCode::NotFound, "empty pak reader");
            }
            return reader->read(path);
        },
        .stamp = [reader](std::string_view path) -> std::optional<FileStamp> {
            if (reader == nullptr) {
                return std::nullopt;
            }
            return reader->stamp(path);
        },
        .open = [reader](std::string_view path) -> Result<std::unique_ptr<platform::ReadStream>> {
            if (reader == nullptr) {
                return make_error(ErrorCode::NotFound, "empty pak reader");
            }
            return reader->open_stream(path);
        },
        .source_bytes = bytes,
    };
}

}
