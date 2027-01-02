#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::net {

class BitWriter {
public:
    void write_bits(std::uint64_t value, int bit_count);
    void write_bool(bool value);
    void write_varuint(std::uint64_t value);
    void write_varint(std::int64_t value);
    void write_quantized_float(float value, float min_val, float max_val, int bits);
    void write_vec3_quantized(Vec3 value, Vec3 min_val, Vec3 max_val, int bits_per_axis);
    void write_smallest_three_quat(const std::array<float, 4>& xyzw, int bits_per_comp = 10);
    void write_bytes(std::span<const std::uint8_t> bytes);
    void write_string(std::string_view text);
    void align_to_byte();

    [[nodiscard]] std::size_t bit_size() const noexcept { return bit_count_; }
    [[nodiscard]] std::size_t byte_size() const noexcept { return bytes_.size(); }
    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept { return bytes_; }
    [[nodiscard]] std::vector<std::uint8_t> take_bytes() noexcept {
        bit_count_ = 0U;
        return std::move(bytes_);
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::size_t bit_count_ = 0U;
};

class BitReader {
public:
    explicit BitReader(std::span<const std::uint8_t> data) noexcept : data_(data) {}

    [[nodiscard]] Result<std::uint64_t> read_bits(int bit_count);
    [[nodiscard]] Result<bool> read_bool();
    [[nodiscard]] Result<std::uint64_t> read_varuint();
    [[nodiscard]] Result<std::int64_t> read_varint();
    [[nodiscard]] Result<float> read_quantized_float(float min_val, float max_val, int bits);
    [[nodiscard]] Result<Vec3> read_vec3_quantized(Vec3 min_val, Vec3 max_val, int bits_per_axis);
    [[nodiscard]] Result<std::array<float, 4>> read_smallest_three_quat(int bits_per_comp = 10);
    [[nodiscard]] Result<std::vector<std::uint8_t>> read_bytes(std::size_t max_bytes = 1U << 20U);
    [[nodiscard]] Result<std::string> read_string(std::size_t max_bytes = 1U << 16U);
    void align_to_byte() noexcept;

    [[nodiscard]] std::size_t bits_read() const noexcept { return bit_pos_; }
    [[nodiscard]] std::size_t bits_remaining() const noexcept {
        const std::size_t total = data_.size() * 8U;
        return bit_pos_ <= total ? total - bit_pos_ : 0U;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t bit_pos_ = 0U;
};

struct NetEntityState {
    std::uint32_t entity_id = 0U;
    Vec3 position{0.0F, 0.0F, 0.0F};
    std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};
    Vec3 scale{1.0F, 1.0F, 1.0F};
    Vec3 velocity{0.0F, 0.0F, 0.0F};
    std::uint32_t flags = 0U;
    std::map<std::uint16_t, float> scalars;
};

struct WorldSnapshot {
    std::uint32_t tick = 0U;
    std::map<std::uint32_t, NetEntityState> entities;
};

struct SnapshotQuantization {
    Vec3 position_min{-4096.0F, -1024.0F, -4096.0F};
    Vec3 position_max{4096.0F, 1024.0F, 4096.0F};
    int position_bits = 18;
    Vec3 velocity_min{-256.0F, -256.0F, -256.0F};
    Vec3 velocity_max{256.0F, 256.0F, 256.0F};
    int velocity_bits = 14;
    Vec3 scale_min{0.01F, 0.01F, 0.01F};
    Vec3 scale_max{64.0F, 64.0F, 64.0F};
    int scale_bits = 12;
    int quat_bits = 10;
    float scalar_min = -10000.0F;
    float scalar_max = 10000.0F;
    int scalar_bits = 16;
    float position_epsilon = 0.001F;
    float velocity_epsilon = 0.005F;
    float scale_epsilon = 0.001F;
    float rotation_epsilon = 1.0e-5F;
    float scalar_epsilon = 0.001F;
};

class SnapshotDeltaCodec {
public:
    static constexpr std::uint32_t kMagic = 0x424E4C53U;
    static constexpr std::uint8_t kVersion = 1U;

    [[nodiscard]] static Result<std::vector<std::uint8_t>>
    encode_delta(const WorldSnapshot* baseline, const WorldSnapshot& current,
                 const SnapshotQuantization& q = {});

    [[nodiscard]] static Result<WorldSnapshot> decode_delta(const WorldSnapshot* baseline,
                                                            std::span<const std::uint8_t> bytes,
                                                            const SnapshotQuantization& q = {});
};

class AckSnapshotWindow {
public:
    explicit AckSnapshotWindow(std::size_t capacity = 64U) noexcept;

    void record_sent(WorldSnapshot snapshot);
    bool acknowledge(std::uint32_t tick);
    [[nodiscard]] const WorldSnapshot* acknowledged_baseline() const noexcept;
    [[nodiscard]] std::uint32_t last_acked_tick() const noexcept { return last_acked_tick_; }
    [[nodiscard]] std::size_t stored_count() const noexcept { return history_.size(); }

private:
    std::size_t capacity_ = 64U;
    std::deque<WorldSnapshot> history_;
    std::uint32_t last_acked_tick_ = 0U;
    bool has_ack_ = false;
};

enum class TransportProtocol : std::uint8_t {
    ENet,
    ENetDtls,
    Quic,
    WebRtc,
    WebSocket,
};

struct DtlsConfig {
    bool enabled = false;
    bool verify_peer = true;
    bool dual_stack_ipv6 = true;
    std::string alpn = "slash-game/1";
    std::string cert_pem;
    std::string key_pem;
    std::string ca_pem;

    [[nodiscard]] Result<void> validate() const;
};

struct SocketEndpoint {
    std::string host;
    std::uint16_t port = 0U;
    bool ipv6 = false;
};

[[nodiscard]] bool is_ipv6_address(std::string_view host) noexcept;
[[nodiscard]] Result<SocketEndpoint> parse_socket_endpoint(std::string_view endpoint,
                                                           std::uint16_t default_port = 0U);
[[nodiscard]] std::string format_socket_endpoint(const SocketEndpoint& endpoint);

}
