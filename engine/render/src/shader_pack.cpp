#include "slash/render/shader_pack.hpp"

#include "slash/core/sha256.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <utility>

namespace slash::render {

namespace {

constexpr std::array<std::uint8_t, 4U> kMagic{'S', 'L', 'S', 'P'};
constexpr std::size_t kHeaderBytes = 4U + 4U + 4U + 32U;
constexpr std::size_t kMaxEntryCount = 100000U;
constexpr std::size_t kMaxStringBytes = 4096U;
constexpr std::size_t kMaxBytecodeBytes = 64U * 1024U * 1024U;

void append_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

void append_u64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (std::uint32_t i = 0U; i < 8U; ++i) {
        out.push_back(static_cast<std::uint8_t>((v >> (i * 8U)) & 0xFFU));
    }
}

bool read_u32(std::span<const std::uint8_t> data, std::size_t& pos, std::uint32_t& out) noexcept {
    if (pos > data.size() || data.size() - pos < 4U) {
        return false;
    }
    out = static_cast<std::uint32_t>(data[pos]) |
          (static_cast<std::uint32_t>(data[pos + 1U]) << 8U) |
          (static_cast<std::uint32_t>(data[pos + 2U]) << 16U) |
          (static_cast<std::uint32_t>(data[pos + 3U]) << 24U);
    pos += 4U;
    return true;
}

bool read_u64(std::span<const std::uint8_t> data, std::size_t& pos, std::uint64_t& out) noexcept {
    if (pos > data.size() || data.size() - pos < 8U) {
        return false;
    }
    out = 0U;
    for (std::uint32_t i = 0U; i < 8U; ++i) {
        out |= static_cast<std::uint64_t>(data[pos + i]) << (i * 8U);
    }
    pos += 8U;
    return true;
}

void append_str(std::vector<std::uint8_t>& out, std::string_view s) {
    append_u32(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

bool read_str(std::span<const std::uint8_t> data, std::size_t& pos, std::string& out) {
    std::uint32_t len = 0U;
    if (!read_u32(data, pos, len) || len > kMaxStringBytes || data.size() - pos < len) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
    pos += len;
    return true;
}

[[nodiscard]] std::string sha256_bytes(std::span<const std::uint8_t> bytes) {
    return sha256_hex(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

[[nodiscard]] std::array<std::uint8_t, 32U> sha256_raw_bytes(std::span<const std::uint8_t> bytes) {
    const std::string hex = sha256_bytes(bytes);
    std::array<std::uint8_t, 32U> out{};
    const auto hex_val = [](char c) noexcept -> std::uint8_t {
        if (c >= '0' && c <= '9') {
            return static_cast<std::uint8_t>(c - '0');
        }
        return static_cast<std::uint8_t>(10 + (c - 'a'));
    };
    for (std::size_t i = 0U; i < 32U; ++i) {
        out[i] =
            static_cast<std::uint8_t>((hex_val(hex[i * 2U]) << 4U) | hex_val(hex[i * 2U + 1U]));
    }
    return out;
}

}

void ShaderPack::clear() noexcept {
    entries_.clear();
}

Result<void> ShaderPack::add_entry(ShaderPackEntry entry) {
    if (entry.key.shader_name.empty() || entry.key.shader_name.size() > kMaxStringBytes) {
        return make_error(ErrorCode::InvalidArgument, "invalid shader_name in ShaderPackEntry");
    }
    if (entry.bytecode.empty() || entry.bytecode.size() > kMaxBytecodeBytes) {
        return make_error(ErrorCode::InvalidArgument, "invalid shader bytecode size");
    }
    if (entry.entry_point.empty() || entry.entry_point.size() > kMaxStringBytes ||
        entry.shader_model.size() > kMaxStringBytes) {
        return make_error(ErrorCode::InvalidArgument, "invalid shader metadata length");
    }
    const std::string computed_sha = sha256_bytes(entry.bytecode);
    if (!entry.sha256.empty() && entry.sha256 != computed_sha) {
        return make_error(ErrorCode::InvalidArgument, "shader entry SHA-256 mismatch");
    }
    entry.sha256 = computed_sha;
    ShaderPackKey key = entry.key;
    entries_.insert_or_assign(std::move(key), std::move(entry));
    return {};
}

const ShaderPackEntry* ShaderPack::find(const ShaderPackKey& key) const noexcept {
    const auto it = entries_.find(key);
    return it != entries_.end() ? &it->second : nullptr;
}

ShaderPackStats ShaderPack::stats() const noexcept {
    ShaderPackStats s;
    s.entry_count = entries_.size();
    s.format_version = kFormatVersion;
    for (const auto& [key, entry] : entries_) {
        (void)key;
        s.total_bytecode_bytes += entry.bytecode.size();
    }
    return s;
}

Result<std::vector<std::uint8_t>> ShaderPack::serialize() const {
    if (entries_.size() > kMaxEntryCount) {
        return make_error(ErrorCode::InvalidArgument, "too many shader pack entries");
    }
    std::vector<std::uint8_t> payload;
    for (const auto& [key, entry] : entries_) {
        append_str(payload, key.shader_name);
        payload.push_back(static_cast<std::uint8_t>(key.stage));
        payload.push_back(static_cast<std::uint8_t>(key.format));
        append_u64(payload, key.variant_hash);
        append_str(payload, entry.shader_model);
        append_str(payload, entry.entry_point);
        append_str(payload, entry.sha256);
        append_u32(payload, static_cast<std::uint32_t>(entry.bytecode.size()));
        payload.insert(payload.end(), entry.bytecode.begin(), entry.bytecode.end());
    }

    const std::array<std::uint8_t, 32U> digest = sha256_raw_bytes(payload);
    std::vector<std::uint8_t> out;
    out.reserve(kHeaderBytes + payload.size());
    out.insert(out.end(), kMagic.begin(), kMagic.end());
    append_u32(out, kFormatVersion);
    append_u32(out, static_cast<std::uint32_t>(entries_.size()));
    out.insert(out.end(), digest.begin(), digest.end());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

Result<ShaderPack> ShaderPack::deserialize(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kHeaderBytes) {
        return make_error(ErrorCode::InvalidArgument, "truncated SLSP shader pack header");
    }
    if (!std::equal(kMagic.begin(), kMagic.end(), bytes.begin())) {
        return make_error(ErrorCode::InvalidArgument, "invalid SLSP magic");
    }
    std::size_t pos = 4U;
    std::uint32_t version = 0U;
    std::uint32_t count = 0U;
    if (!read_u32(bytes, pos, version) || !read_u32(bytes, pos, count)) {
        return make_error(ErrorCode::InvalidArgument, "failed to read SLSP header fields");
    }
    if (version != kFormatVersion) {
        return make_error(ErrorCode::InvalidArgument, "unsupported SLSP shader pack version");
    }
    if (count > kMaxEntryCount) {
        return make_error(ErrorCode::InvalidArgument, "SLSP entry count exceeds limit");
    }
    std::array<std::uint8_t, 32U> expected_digest{};
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(pos), 32U, expected_digest.begin());
    pos += 32U;

    const std::span<const std::uint8_t> payload = bytes.subspan(pos);
    if (sha256_raw_bytes(payload) != expected_digest) {
        return make_error(ErrorCode::InvalidArgument, "SLSP payload SHA-256 verification failed");
    }

    ShaderPack pack;
    for (std::uint32_t i = 0U; i < count; ++i) {
        ShaderPackEntry entry;
        if (!read_str(bytes, pos, entry.key.shader_name)) {
            return make_error(ErrorCode::InvalidArgument, "corrupt shader_name in SLSP");
        }
        if (bytes.size() - pos < 2U) {
            return make_error(ErrorCode::InvalidArgument, "truncated stage/format in SLSP");
        }
        const std::uint8_t stage_u8 = bytes[pos++];
        const std::uint8_t format_u8 = bytes[pos++];
        if (stage_u8 > static_cast<std::uint8_t>(ShaderPackStage::RayGen) ||
            format_u8 > static_cast<std::uint8_t>(ShaderBytecodeFormat::Wgsl)) {
            return make_error(ErrorCode::InvalidArgument, "invalid stage/format enum in SLSP");
        }
        entry.key.stage = static_cast<ShaderPackStage>(stage_u8);
        entry.key.format = static_cast<ShaderBytecodeFormat>(format_u8);
        if (!read_u64(bytes, pos, entry.key.variant_hash) ||
            !read_str(bytes, pos, entry.shader_model) || !read_str(bytes, pos, entry.entry_point) ||
            !read_str(bytes, pos, entry.sha256)) {
            return make_error(ErrorCode::InvalidArgument, "corrupt shader metadata in SLSP");
        }
        std::uint32_t bc_size = 0U;
        if (!read_u32(bytes, pos, bc_size) || bc_size == 0U || bc_size > kMaxBytecodeBytes ||
            bytes.size() - pos < bc_size) {
            return make_error(ErrorCode::InvalidArgument, "corrupt shader bytecode in SLSP");
        }
        entry.bytecode.assign(bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                              bytes.begin() + static_cast<std::ptrdiff_t>(pos + bc_size));
        pos += bc_size;
        auto added = pack.add_entry(std::move(entry));
        if (!added) {
            return added.error();
        }
    }
    if (pos != bytes.size()) {
        return make_error(ErrorCode::InvalidArgument, "trailing garbage in SLSP shader pack");
    }
    return pack;
}

Result<void> ShaderPack::save_file(const std::filesystem::path& path) const {
    auto blob = serialize();
    if (!blob) {
        return blob.error();
    }
    std::error_code ec;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::PlatformFailure,
                              "failed creating shader pack directory: " + ec.message());
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed opening shader pack for write: " + path.string());
    }
    if (!blob.value().empty()) {
        out.write(reinterpret_cast<const char*>(blob.value().data()),
                  static_cast<std::streamsize>(blob.value().size()));
    }
    out.flush();
    if (!out.good()) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed writing shader pack: " + path.string());
    }
    return {};
}

Result<ShaderPack> ShaderPack::load_file(const std::filesystem::path& path) {
    std::error_code ec;
    const std::filesystem::file_status st = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(st)) {
        return make_error(ErrorCode::NotFound, "shader pack not found: " + path.string());
    }
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return make_error(ErrorCode::NotFound, "failed opening shader pack: " + path.string());
    }
    const std::streampos end_pos = in.tellg();
    if (end_pos < 0) {
        return make_error(ErrorCode::PlatformFailure,
                          "failed sizing shader pack: " + path.string());
    }
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(end_pos));
    in.seekg(0, std::ios::beg);
    if (!raw.empty()) {
        in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        if (!in.good()) {
            return make_error(ErrorCode::PlatformFailure,
                              "failed reading shader pack: " + path.string());
        }
    }
    return deserialize(raw);
}

Result<ShaderPackEntry> ShaderPack::package_dxc_sm6_entry(
    std::string shader_name, ShaderPackStage stage, std::uint64_t variant_hash,
    std::string shader_model, std::string entry_point, std::vector<std::uint8_t> dxil_bytecode) {
    if (!shader_model.starts_with("cs_6_") && !shader_model.starts_with("vs_6_") &&
        !shader_model.starts_with("ps_6_") && !shader_model.starts_with("ms_6_") &&
        !shader_model.starts_with("lib_6_")) {
        return make_error(ErrorCode::InvalidArgument,
                          "DXC SM6 shader_model must be *_6_x: " + shader_model);
    }
    if (dxil_bytecode.size() < 4U || dxil_bytecode[0] != 'D' || dxil_bytecode[1] != 'X' ||
        dxil_bytecode[2] != 'B' || dxil_bytecode[3] != 'C') {
        return make_error(ErrorCode::InvalidArgument, "DXIL container must begin with DXBC header");
    }
    ShaderPackEntry entry;
    entry.key.shader_name = std::move(shader_name);
    entry.key.stage = stage;
    entry.key.format = ShaderBytecodeFormat::Dxil;
    entry.key.variant_hash = variant_hash;
    entry.shader_model = std::move(shader_model);
    entry.entry_point = std::move(entry_point);
    entry.sha256 = sha256_bytes(dxil_bytecode);
    entry.bytecode = std::move(dxil_bytecode);
    return entry;
}

}
