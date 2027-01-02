#include "slash/net/binary_protocol.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace slash::net {
namespace {

constexpr float kInvSqrt2 = 0.70710678118654752440F;

bool vec3_changed(Vec3 a, Vec3 b, float eps) noexcept {
    return std::abs(a.x - b.x) > eps || std::abs(a.y - b.y) > eps || std::abs(a.z - b.z) > eps;
}

std::array<float, 4> normalize_quat(const std::array<float, 4>& q) noexcept {
    const float len2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(len2) || len2 <= 1e-12F) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    const float inv = 1.0F / std::sqrt(len2);
    return {q[0] * inv, q[1] * inv, q[2] * inv, q[3] * inv};
}

bool quat_changed(const std::array<float, 4>& a, const std::array<float, 4>& b,
                  float eps) noexcept {
    for (std::size_t i = 0U; i < 4U; ++i) {
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) {
            return true;
        }
    }
    const std::array<float, 4> na = normalize_quat(a);
    const std::array<float, 4> nb = normalize_quat(b);
    const float dot =
        std::clamp(na[0] * nb[0] + na[1] * nb[1] + na[2] * nb[2] + na[3] * nb[3], -1.0F, 1.0F);
    return (1.0F - std::abs(dot)) > eps;
}

bool is_hex_digit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool is_valid_ipv4_literal(std::string_view text) noexcept {
    int octets = 0;
    std::size_t pos = 0U;
    while (pos < text.size() && octets < 4) {
        const std::size_t dot = text.find('.', pos);
        const std::string_view part =
            dot == std::string_view::npos ? text.substr(pos) : text.substr(pos, dot - pos);
        if (part.empty() || part.size() > 3U) {
            return false;
        }
        unsigned val = 0U;
        const auto r = std::from_chars(part.data(), part.data() + part.size(), val);
        if (r.ec != std::errc{} || r.ptr != part.data() + part.size() || val > 255U) {
            return false;
        }
        ++octets;
        if (dot == std::string_view::npos) {
            pos = text.size();
            break;
        }
        pos = dot + 1U;
        if (pos == text.size()) {
            return false;
        }
    }
    return octets == 4 && pos == text.size();
}

bool is_valid_ipv6_literal(std::string_view host) noexcept {
    if (host.empty()) {
        return false;
    }
    const std::size_t pct = host.find('%');
    if (pct != std::string_view::npos) {
        const std::string_view zone = host.substr(pct + 1U);
        if (zone.empty()) {
            return false;
        }
        for (const char c : zone) {
            if (c <= 0x20 || c >= 0x7F || c == '[' || c == ']' || c == ':' || c == '%') {
                return false;
            }
        }
        host = host.substr(0U, pct);
    }
    if (host.empty() || host.find(':') == std::string_view::npos) {
        return false;
    }

    const std::size_t double_colon = host.find("::");
    const bool has_compress = double_colon != std::string_view::npos;
    if (has_compress && host.find("::", double_colon + 2U) != std::string_view::npos) {
        return false;
    }
    if (host.find(":::") != std::string_view::npos) {
        return false;
    }

    auto count_groups = [](std::string_view seg, bool allow_ipv4_tail) -> int {
        if (seg.empty()) {
            return 0;
        }
        if (seg.front() == ':' || seg.back() == ':') {
            return -1;
        }
        int groups = 0;
        std::size_t pos = 0U;
        while (pos < seg.size()) {
            const std::size_t colon = seg.find(':', pos);
            const std::string_view part =
                colon == std::string_view::npos ? seg.substr(pos) : seg.substr(pos, colon - pos);
            if (part.empty()) {
                return -1;
            }
            if (allow_ipv4_tail && colon == std::string_view::npos &&
                part.find('.') != std::string_view::npos) {
                if (!is_valid_ipv4_literal(part)) {
                    return -1;
                }
                groups += 2;
                break;
            }
            if (part.size() > 4U) {
                return -1;
            }
            for (const char c : part) {
                if (!is_hex_digit(c)) {
                    return -1;
                }
            }
            ++groups;
            if (colon == std::string_view::npos) {
                break;
            }
            pos = colon + 1U;
        }
        return groups;
    };

    if (has_compress) {
        const std::string_view left = host.substr(0U, double_colon);
        const std::string_view right = host.substr(double_colon + 2U);
        const int lg = count_groups(left, false);
        const int rg = count_groups(right, true);
        return lg >= 0 && rg >= 0 && (lg + rg) < 8;
    }
    return count_groups(host, true) == 8;
}

}

void BitWriter::write_bits(std::uint64_t value, int bit_count) {
    if (bit_count <= 0) {
        return;
    }
    const int count = std::min(bit_count, 64);
    for (int i = 0; i < count; ++i) {
        const std::size_t byte_idx = bit_count_ / 8U;
        const std::size_t bit_idx = bit_count_ % 8U;
        if (byte_idx >= bytes_.size()) {
            bytes_.push_back(0U);
        }
        if (((value >> static_cast<unsigned>(i)) & 1ULL) != 0ULL) {
            bytes_[byte_idx] = static_cast<std::uint8_t>(bytes_[byte_idx] | (1U << bit_idx));
        }
        ++bit_count_;
    }
}

void BitWriter::write_bool(bool value) {
    write_bits(value ? 1ULL : 0ULL, 1);
}

void BitWriter::write_varuint(std::uint64_t value) {
    while (value >= 0x80ULL) {
        write_bits((value & 0x7FULL) | 0x80ULL, 8);
        value >>= 7U;
    }
    write_bits(value & 0x7FULL, 8);
}

void BitWriter::write_varint(std::int64_t value) {
    const auto u = static_cast<std::uint64_t>(value);
    const std::uint64_t zigzag = (u << 1U) ^ static_cast<std::uint64_t>(value >> 63);
    write_varuint(zigzag);
}

void BitWriter::write_quantized_float(float value, float min_val, float max_val, int bits) {
    const int clamped_bits = std::clamp(bits, 1, 24);
    const std::uint64_t max_code = (1ULL << static_cast<unsigned>(clamped_bits)) - 1ULL;
    const double span = static_cast<double>(max_val) - static_cast<double>(min_val);
    if (!std::isfinite(value) || !std::isfinite(min_val) || !std::isfinite(max_val) ||
        !std::isfinite(span) || span <= 0.0) {
        write_bits(0ULL, clamped_bits);
        return;
    }
    const double norm =
        std::clamp((static_cast<double>(value) - static_cast<double>(min_val)) / span, 0.0, 1.0);
    const auto code =
        static_cast<std::uint64_t>(std::llround(norm * static_cast<double>(max_code)));
    write_bits(std::min(code, max_code), clamped_bits);
}

void BitWriter::write_vec3_quantized(Vec3 value, Vec3 min_val, Vec3 max_val, int bits_per_axis) {
    write_quantized_float(value.x, min_val.x, max_val.x, bits_per_axis);
    write_quantized_float(value.y, min_val.y, max_val.y, bits_per_axis);
    write_quantized_float(value.z, min_val.z, max_val.z, bits_per_axis);
}

void BitWriter::write_smallest_three_quat(const std::array<float, 4>& xyzw, int bits_per_comp) {
    const int clamped_bits = std::clamp(bits_per_comp, 4, 16);
    std::array<float, 4> q = normalize_quat(xyzw);
    std::size_t largest = 0U;
    float max_abs = std::abs(q[0]);
    for (std::size_t i = 1U; i < 4U; ++i) {
        const float a = std::abs(q[i]);
        if (a > max_abs) {
            max_abs = a;
            largest = i;
        }
    }
    if (q[largest] < 0.0F) {
        for (float& c : q) {
            c = -c;
        }
    }
    write_bits(static_cast<std::uint64_t>(largest), 2);
    for (std::size_t i = 0U; i < 4U; ++i) {
        if (i == largest) {
            continue;
        }
        write_quantized_float(q[i], -kInvSqrt2, kInvSqrt2, clamped_bits);
    }
}

void BitWriter::write_bytes(std::span<const std::uint8_t> bytes) {
    write_varuint(bytes.size());
    align_to_byte();
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
    bit_count_ = bytes_.size() * 8U;
}

void BitWriter::write_string(std::string_view text) {
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    write_bytes(std::span<const std::uint8_t>(ptr, text.size()));
}

void BitWriter::align_to_byte() {
    const std::size_t rem = bit_count_ % 8U;
    if (rem != 0U) {
        bit_count_ += 8U - rem;
    }
}

Result<std::uint64_t> BitReader::read_bits(int bit_count) {
    if (bit_count < 0 || bit_count > 64) {
        return make_error(ErrorCode::InvalidArgument, "invalid bit count in BitReader");
    }
    if (bit_count == 0) {
        return std::uint64_t{0ULL};
    }
    if (static_cast<std::size_t>(bit_count) > bits_remaining()) {
        return make_error(ErrorCode::InvalidArgument, "truncated binary network packet");
    }
    std::uint64_t out = 0ULL;
    for (int i = 0; i < bit_count; ++i) {
        const std::size_t byte_idx = bit_pos_ / 8U;
        const std::size_t bit_idx = bit_pos_ % 8U;
        if (((data_[byte_idx] >> bit_idx) & 1U) != 0U) {
            out |= (1ULL << static_cast<unsigned>(i));
        }
        ++bit_pos_;
    }
    return out;
}

Result<bool> BitReader::read_bool() {
    auto bit = read_bits(1);
    if (!bit) {
        return bit.error();
    }
    return bit.value() != 0ULL;
}

Result<std::uint64_t> BitReader::read_varuint() {
    std::uint64_t result = 0ULL;
    unsigned shift = 0U;
    for (int i = 0; i < 10; ++i) {
        auto byte = read_bits(8);
        if (!byte) {
            return byte.error();
        }
        const std::uint64_t chunk = byte.value() & 0x7FULL;
        if (i == 9 && chunk > 1ULL) {
            return make_error(ErrorCode::InvalidArgument, "varuint overflow in binary packet");
        }
        result |= (chunk << shift);
        if ((byte.value() & 0x80ULL) == 0ULL) {
            return result;
        }
        shift += 7U;
    }
    return make_error(ErrorCode::InvalidArgument, "unterminated varuint in binary packet");
}

Result<std::int64_t> BitReader::read_varint() {
    auto raw = read_varuint();
    if (!raw) {
        return raw.error();
    }
    const std::uint64_t u = raw.value();
    return static_cast<std::int64_t>((u >> 1U) ^ (0ULL - (u & 1ULL)));
}

Result<float> BitReader::read_quantized_float(float min_val, float max_val, int bits) {
    const int clamped_bits = std::clamp(bits, 1, 24);
    const auto code = read_bits(clamped_bits);
    if (!code) {
        return code.error();
    }
    const double span = static_cast<double>(max_val) - static_cast<double>(min_val);
    if (!std::isfinite(min_val) || !std::isfinite(max_val) || !std::isfinite(span) || span <= 0.0) {
        return std::isfinite(min_val) ? min_val : 0.0F;
    }
    const std::uint64_t max_code = (1ULL << static_cast<unsigned>(clamped_bits)) - 1ULL;
    const double t = static_cast<double>(code.value()) / static_cast<double>(max_code);
    return static_cast<float>(static_cast<double>(min_val) + t * span);
}

Result<Vec3> BitReader::read_vec3_quantized(Vec3 min_val, Vec3 max_val, int bits_per_axis) {
    const auto x = read_quantized_float(min_val.x, max_val.x, bits_per_axis);
    if (!x) {
        return x.error();
    }
    const auto y = read_quantized_float(min_val.y, max_val.y, bits_per_axis);
    if (!y) {
        return y.error();
    }
    const auto z = read_quantized_float(min_val.z, max_val.z, bits_per_axis);
    if (!z) {
        return z.error();
    }
    return Vec3{x.value(), y.value(), z.value()};
}

Result<std::array<float, 4>> BitReader::read_smallest_three_quat(int bits_per_comp) {
    const int clamped_bits = std::clamp(bits_per_comp, 4, 16);
    const auto idx = read_bits(2);
    if (!idx) {
        return idx.error();
    }
    const auto largest = static_cast<std::size_t>(idx.value());
    std::array<float, 4> q{};
    float sum_sq = 0.0F;
    for (std::size_t i = 0U; i < 4U; ++i) {
        if (i == largest) {
            continue;
        }
        const auto comp = read_quantized_float(-kInvSqrt2, kInvSqrt2, clamped_bits);
        if (!comp) {
            return comp.error();
        }
        q[i] = comp.value();
        sum_sq += q[i] * q[i];
    }
    q[largest] = std::sqrt(std::max(0.0F, 1.0F - sum_sq));
    return normalize_quat(q);
}

Result<std::vector<std::uint8_t>> BitReader::read_bytes(std::size_t max_bytes) {
    const auto len = read_varuint();
    if (!len) {
        return len.error();
    }
    if (len.value() > max_bytes) {
        return make_error(ErrorCode::InvalidArgument, "binary packet payload exceeds maximum size");
    }
    align_to_byte();
    const std::size_t byte_pos = bit_pos_ / 8U;
    const auto count = static_cast<std::size_t>(len.value());
    if (count > data_.size() - byte_pos) {
        return make_error(ErrorCode::InvalidArgument, "truncated byte slice in binary packet");
    }
    std::vector<std::uint8_t> out(data_.begin() + static_cast<std::ptrdiff_t>(byte_pos),
                                  data_.begin() + static_cast<std::ptrdiff_t>(byte_pos + count));
    bit_pos_ += count * 8U;
    return out;
}

Result<std::string> BitReader::read_string(std::size_t max_bytes) {
    const auto raw = read_bytes(max_bytes);
    if (!raw) {
        return raw.error();
    }
    if (raw.value().empty()) {
        return std::string{};
    }
    return std::string(reinterpret_cast<const char*>(raw.value().data()), raw.value().size());
}

void BitReader::align_to_byte() noexcept {
    const std::size_t rem = bit_pos_ % 8U;
    if (rem != 0U) {
        bit_pos_ = std::min(bit_pos_ + (8U - rem), data_.size() * 8U);
    }
}

Result<std::vector<std::uint8_t>> SnapshotDeltaCodec::encode_delta(const WorldSnapshot* baseline,
                                                                   const WorldSnapshot& current,
                                                                   const SnapshotQuantization& q) {
    BitWriter writer;
    writer.write_bits(kMagic, 32);
    writer.write_bits(kVersion, 8);
    writer.write_bool(baseline != nullptr);
    writer.write_varuint(current.tick);
    writer.write_varuint(baseline != nullptr ? baseline->tick : 0U);

    std::vector<std::uint32_t> removed;
    if (baseline != nullptr) {
        for (const auto& [id, st] : baseline->entities) {
            (void)st;
            if (!current.entities.contains(id)) {
                removed.push_back(id);
            }
        }
    }
    writer.write_varuint(removed.size());
    for (const std::uint32_t id : removed) {
        writer.write_varuint(id);
    }

    struct PendingEntity {
        std::uint32_t id = 0U;
        std::uint8_t mask = 0U;
        const NetEntityState* state = nullptr;
        std::vector<std::uint16_t> removed_scalars;
        std::vector<std::pair<std::uint16_t, float>> changed_scalars;
    };
    std::vector<PendingEntity> updates;
    for (const auto& [id, cur] : current.entities) {
        const NetEntityState* base = nullptr;
        if (baseline != nullptr) {
            const auto it = baseline->entities.find(id);
            if (it != baseline->entities.end()) {
                base = &it->second;
            }
        }
        PendingEntity upd;
        upd.id = id;
        upd.state = &cur;
        if (base == nullptr) {
            upd.mask = 0x1FU;
            for (const auto& [sk, sv] : cur.scalars) {
                upd.changed_scalars.emplace_back(sk, sv);
            }
            if (!upd.changed_scalars.empty()) {
                upd.mask |= 0x20U;
            }
        } else {
            if (vec3_changed(base->position, cur.position, q.position_epsilon)) {
                upd.mask |= 0x01U;
            }
            if (quat_changed(base->rotation, cur.rotation, q.rotation_epsilon)) {
                upd.mask |= 0x02U;
            }
            if (vec3_changed(base->scale, cur.scale, q.scale_epsilon)) {
                upd.mask |= 0x04U;
            }
            if (vec3_changed(base->velocity, cur.velocity, q.velocity_epsilon)) {
                upd.mask |= 0x08U;
            }
            if (base->flags != cur.flags) {
                upd.mask |= 0x10U;
            }
            for (const auto& [sk, bv] : base->scalars) {
                (void)bv;
                if (!cur.scalars.contains(sk)) {
                    upd.removed_scalars.push_back(sk);
                }
            }
            for (const auto& [sk, cv] : cur.scalars) {
                const auto bit = base->scalars.find(sk);
                if (bit == base->scalars.end() || std::abs(bit->second - cv) > q.scalar_epsilon) {
                    upd.changed_scalars.emplace_back(sk, cv);
                }
            }
            if (!upd.removed_scalars.empty() || !upd.changed_scalars.empty()) {
                upd.mask |= 0x20U;
            }
        }
        if (upd.mask != 0U) {
            updates.push_back(std::move(upd));
        }
    }

    writer.write_varuint(updates.size());
    for (const PendingEntity& upd : updates) {
        writer.write_varuint(upd.id);
        writer.write_bits(upd.mask, 6);
        if ((upd.mask & 0x01U) != 0U) {
            writer.write_vec3_quantized(upd.state->position, q.position_min, q.position_max,
                                        q.position_bits);
        }
        if ((upd.mask & 0x02U) != 0U) {
            writer.write_smallest_three_quat(upd.state->rotation, q.quat_bits);
        }
        if ((upd.mask & 0x04U) != 0U) {
            writer.write_vec3_quantized(upd.state->scale, q.scale_min, q.scale_max, q.scale_bits);
        }
        if ((upd.mask & 0x08U) != 0U) {
            writer.write_vec3_quantized(upd.state->velocity, q.velocity_min, q.velocity_max,
                                        q.velocity_bits);
        }
        if ((upd.mask & 0x10U) != 0U) {
            writer.write_varuint(upd.state->flags);
        }
        if ((upd.mask & 0x20U) != 0U) {
            writer.write_varuint(upd.removed_scalars.size());
            for (const std::uint16_t sk : upd.removed_scalars) {
                writer.write_bits(sk, 16);
            }
            writer.write_varuint(upd.changed_scalars.size());
            for (const auto& [sk, sv] : upd.changed_scalars) {
                writer.write_bits(sk, 16);
                writer.write_quantized_float(sv, q.scalar_min, q.scalar_max, q.scalar_bits);
            }
        }
    }
    return writer.take_bytes();
}

Result<WorldSnapshot> SnapshotDeltaCodec::decode_delta(const WorldSnapshot* baseline,
                                                       std::span<const std::uint8_t> bytes,
                                                       const SnapshotQuantization& q) {
    BitReader reader(bytes);
    auto magic = reader.read_bits(32);
    if (!magic || magic.value() != kMagic) {
        return make_error(ErrorCode::InvalidArgument, "invalid binary snapshot magic");
    }
    auto version = reader.read_bits(8);
    if (!version || version.value() != kVersion) {
        return make_error(ErrorCode::InvalidArgument, "unsupported binary snapshot version");
    }
    auto has_baseline = reader.read_bool();
    if (!has_baseline) {
        return has_baseline.error();
    }
    const auto tick = reader.read_varuint();
    const auto base_tick = reader.read_varuint();
    if (!tick || !base_tick) {
        return !tick ? tick.error() : base_tick.error();
    }
    constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    if (tick.value() > kMaxU32 || base_tick.value() > kMaxU32) {
        return make_error(ErrorCode::InvalidArgument, "snapshot tick exceeds uint32 range");
    }
    if (has_baseline.value()) {
        if (baseline == nullptr ||
            baseline->tick != static_cast<std::uint32_t>(base_tick.value())) {
            return make_error(ErrorCode::Conflict, "snapshot delta baseline tick mismatch");
        }
    }

    WorldSnapshot out;
    if (has_baseline.value() && baseline != nullptr) {
        out = *baseline;
    }
    out.tick = static_cast<std::uint32_t>(tick.value());

    const auto removed_count = reader.read_varuint();
    if (!removed_count) {
        return removed_count.error();
    }
    if (removed_count.value() > 1000000ULL) {
        return make_error(ErrorCode::InvalidArgument, "excessive removed entity count");
    }
    for (std::uint64_t i = 0; i < removed_count.value(); ++i) {
        const auto id = reader.read_varuint();
        if (!id) {
            return id.error();
        }
        if (id.value() > kMaxU32) {
            return make_error(ErrorCode::InvalidArgument, "removed entity id exceeds uint32 range");
        }
        out.entities.erase(static_cast<std::uint32_t>(id.value()));
    }

    const auto update_count = reader.read_varuint();
    if (!update_count) {
        return update_count.error();
    }
    if (update_count.value() > 1000000ULL) {
        return make_error(ErrorCode::InvalidArgument, "excessive updated entity count");
    }
    for (std::uint64_t i = 0; i < update_count.value(); ++i) {
        const auto id_val = reader.read_varuint();
        const auto mask_val = reader.read_bits(6);
        if (!id_val || !mask_val) {
            return !id_val ? id_val.error() : mask_val.error();
        }
        if (id_val.value() > kMaxU32) {
            return make_error(ErrorCode::InvalidArgument, "updated entity id exceeds uint32 range");
        }
        const auto id = static_cast<std::uint32_t>(id_val.value());
        const auto mask = static_cast<std::uint8_t>(mask_val.value());
        NetEntityState& state = out.entities[id];
        state.entity_id = id;
        if ((mask & 0x01U) != 0U) {
            const auto p =
                reader.read_vec3_quantized(q.position_min, q.position_max, q.position_bits);
            if (!p) {
                return p.error();
            }
            state.position = p.value();
        }
        if ((mask & 0x02U) != 0U) {
            const auto r = reader.read_smallest_three_quat(q.quat_bits);
            if (!r) {
                return r.error();
            }
            state.rotation = r.value();
        }
        if ((mask & 0x04U) != 0U) {
            const auto s = reader.read_vec3_quantized(q.scale_min, q.scale_max, q.scale_bits);
            if (!s) {
                return s.error();
            }
            state.scale = s.value();
        }
        if ((mask & 0x08U) != 0U) {
            const auto v =
                reader.read_vec3_quantized(q.velocity_min, q.velocity_max, q.velocity_bits);
            if (!v) {
                return v.error();
            }
            state.velocity = v.value();
        }
        if ((mask & 0x10U) != 0U) {
            const auto f = reader.read_varuint();
            if (!f) {
                return f.error();
            }
            if (f.value() > kMaxU32) {
                return make_error(ErrorCode::InvalidArgument,
                                  "entity flags value exceeds uint32 range");
            }
            state.flags = static_cast<std::uint32_t>(f.value());
        }
        if ((mask & 0x20U) != 0U) {
            const auto rem_sc = reader.read_varuint();
            if (!rem_sc || rem_sc.value() > 65536ULL) {
                return make_error(ErrorCode::InvalidArgument, "invalid removed scalar count");
            }
            for (std::uint64_t j = 0; j < rem_sc.value(); ++j) {
                const auto sk = reader.read_bits(16);
                if (!sk) {
                    return sk.error();
                }
                state.scalars.erase(static_cast<std::uint16_t>(sk.value()));
            }
            const auto chg_sc = reader.read_varuint();
            if (!chg_sc || chg_sc.value() > 65536ULL) {
                return make_error(ErrorCode::InvalidArgument, "invalid changed scalar count");
            }
            for (std::uint64_t j = 0; j < chg_sc.value(); ++j) {
                const auto sk = reader.read_bits(16);
                const auto sv =
                    reader.read_quantized_float(q.scalar_min, q.scalar_max, q.scalar_bits);
                if (!sk || !sv) {
                    return !sk ? sk.error() : sv.error();
                }
                state.scalars[static_cast<std::uint16_t>(sk.value())] = sv.value();
            }
        }
    }
    return out;
}

AckSnapshotWindow::AckSnapshotWindow(std::size_t capacity) noexcept
    : capacity_(std::max<std::size_t>(capacity, 1U)) {}

void AckSnapshotWindow::record_sent(WorldSnapshot snapshot) {
    history_.push_back(std::move(snapshot));
    while (history_.size() > capacity_) {
        if (has_ack_ && history_.front().tick == last_acked_tick_) {
            has_ack_ = false;
        }
        history_.pop_front();
    }
}

bool AckSnapshotWindow::acknowledge(std::uint32_t tick) {
    if (has_ack_) {
        const std::uint32_t diff = tick - last_acked_tick_;
        if (diff == 0U || diff >= 0x80000000U) {
            return false;
        }
    }
    const auto it =
        std::ranges::find_if(history_, [tick](const WorldSnapshot& s) { return s.tick == tick; });
    if (it == history_.end()) {
        return false;
    }
    history_.erase(history_.begin(), it);
    last_acked_tick_ = tick;
    has_ack_ = true;
    return true;
}

const WorldSnapshot* AckSnapshotWindow::acknowledged_baseline() const noexcept {
    if (!has_ack_ || history_.empty()) {
        return nullptr;
    }
    return &history_.front();
}

Result<void> DtlsConfig::validate() const {
    if (!enabled) {
        return {};
    }
    if (cert_pem.empty() || key_pem.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "DTLS requires both certificate and private key PEM data");
    }
    if (alpn.empty()) {
        return make_error(ErrorCode::InvalidArgument, "DTLS ALPN protocol must not be empty");
    }
    return {};
}

bool is_ipv6_address(std::string_view host) noexcept {
    if (host.empty()) {
        return false;
    }
    if (host.front() == '[' && host.back() == ']') {
        host.remove_prefix(1U);
        host.remove_suffix(1U);
    }
    return is_valid_ipv6_literal(host);
}

Result<SocketEndpoint> parse_socket_endpoint(std::string_view endpoint,
                                             std::uint16_t default_port) {
    if (endpoint.empty()) {
        return make_error(ErrorCode::InvalidArgument, "empty network endpoint");
    }
    SocketEndpoint out;
    out.port = default_port;
    if (endpoint.front() == '[') {
        const std::size_t close = endpoint.find(']');
        if (close == std::string_view::npos || close == 1U) {
            return make_error(ErrorCode::InvalidArgument, "malformed bracketed IPv6 endpoint");
        }
        const std::string_view host_part = endpoint.substr(1U, close - 1U);
        if (!is_valid_ipv6_literal(host_part)) {
            return make_error(ErrorCode::InvalidArgument, "invalid IPv6 address in brackets");
        }
        out.host = std::string(host_part);
        out.ipv6 = true;
        if (close + 1U < endpoint.size()) {
            if (endpoint[close + 1U] != ':') {
                return make_error(ErrorCode::InvalidArgument, "expected ':' after IPv6 host");
            }
            const std::string_view port_str = endpoint.substr(close + 2U);
            unsigned p = 0U;
            const auto r = std::from_chars(port_str.data(), port_str.data() + port_str.size(), p);
            if (r.ec != std::errc{} || r.ptr != port_str.data() + port_str.size() || p > 65535U) {
                return make_error(ErrorCode::InvalidArgument, "invalid port in IPv6 endpoint");
            }
            out.port = static_cast<std::uint16_t>(p);
        }
        return out;
    }

    const std::size_t first_colon = endpoint.find(':');
    const std::size_t last_colon = endpoint.rfind(':');
    if (first_colon != std::string_view::npos && first_colon != last_colon) {
        if (!is_valid_ipv6_literal(endpoint)) {
            return make_error(ErrorCode::InvalidArgument, "invalid unbracketed IPv6 endpoint");
        }
        out.host = std::string(endpoint);
        out.ipv6 = true;
        return out;
    }
    if (first_colon != std::string_view::npos) {
        out.host = std::string(endpoint.substr(0U, first_colon));
        const std::string_view port_str = endpoint.substr(first_colon + 1U);
        unsigned p = 0U;
        const auto r = std::from_chars(port_str.data(), port_str.data() + port_str.size(), p);
        if (r.ec != std::errc{} || r.ptr != port_str.data() + port_str.size() || p > 65535U) {
            return make_error(ErrorCode::InvalidArgument, "invalid port in endpoint");
        }
        out.port = static_cast<std::uint16_t>(p);
    } else {
        out.host = std::string(endpoint);
    }
    if (out.host.empty()) {
        return make_error(ErrorCode::InvalidArgument, "missing host in network endpoint");
    }
    return out;
}

std::string format_socket_endpoint(const SocketEndpoint& endpoint) {
    if (endpoint.ipv6) {
        return "[" + endpoint.host + "]:" + std::to_string(endpoint.port);
    }
    return endpoint.host + ":" + std::to_string(endpoint.port);
}

}
